#include "MCP/DreamSFXMCP.h"

#include "MCP/DreamSFXMCPProtocol.h"
#include "MCP/DreamSFXMCPPorts.h"
#include "MCP/DreamSFXMCPSettings.h"
#include "Agent/DreamSFXAgent.h"

#include "Containers/Ticker.h"
#include "Editor.h"
#include "Engine/Engine.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "HttpServerModule.h"
#include "HttpServerRequest.h"
#include "HttpServerResponse.h"
#include "IHttpRouter.h"
#include "IPAddress.h"
#include "LevelEditorViewport.h"
#include "Misc/App.h"
#include "Misc/ByteSwap.h"
#include "Misc/CommandLine.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/CoreDelegates.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "RHI.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Settings/EditorLoadingSavingSettings.h"
#include "SocketSubsystem.h"
#include "Sockets.h"

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
THIRD_PARTY_INCLUDES_START
#include <WinSock2.h>
#include <iphlpapi.h>
THIRD_PARTY_INCLUDES_END
#include "Windows/HideWindowsPlatformTypes.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogDreamSFXMCP, Log, All);

namespace DreamSFX::MCP
{
namespace
{
    FString Json(const FObject& Object)
    {
        FString Text;
        FJsonSerializer::Serialize(Object, TJsonWriterFactory<TCHAR,TCondensedJsonPrintPolicy<TCHAR>>::Create(&Text));
        return Text;
    }

    FString AccessToken()
    {
        FString Value = FPlatformMisc::GetEnvironmentVariable(TEXT("DREAM_MCP_TOKEN")).TrimStartAndEnd();
        if (Value.IsEmpty()) FParse::Value(FCommandLine::Get(), TEXT("-DreamMCPToken="), Value);
        if (!Value.IsEmpty()) return Value;
        return FGuid::NewGuid().ToString(EGuidFormats::Digits) + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    }

    // HTTPServer reads its address from config, using the first entry for the port. Restore the
    // original array before returning to the editor. The route is never bound to a wildcard listener.
    TSharedPtr<IHttpRouter> LocalRouter(FHttpServerModule& Server, int32 Port)
    {
        constexpr const TCHAR* Section = TEXT("HTTPServer.Listeners");
        constexpr const TCHAR* Key = TEXT("ListenerOverrides");
        const TSet<FString> Changed{FString(Section)};
        TArray<FString> Previous;
        GConfig->GetArray(Section, Key, Previous, GEngineIni);
        TArray<FString> Overrides = Previous;
        Overrides.Insert(FString::Printf(TEXT("(Port=%d,BindAddress=127.0.0.1,ReuseAddressAndPort=false)"), Port), 0);
        GConfig->SetArray(Section, Key, Overrides, GEngineIni);
        FCoreDelegates::TSOnConfigSectionsChanged().Broadcast(GEngineIni, Changed);
        TArray<FString> Active;
        GConfig->GetArray(Section, Key, Active, GEngineIni);
        TSharedPtr<IHttpRouter> Router;
        if (!Active.IsEmpty() && Active[0] == Overrides[0])
            Router = Server.GetHttpRouter(static_cast<uint32>(Port), true);
        if (Previous.IsEmpty()) GConfig->RemoveKey(Section, Key, GEngineIni);
        else GConfig->SetArray(Section, Key, Previous, GEngineIni);
        FCoreDelegates::TSOnConfigSectionsChanged().Broadcast(GEngineIni, Changed);
        return Router;
    }

    // GetHttpRouter can reuse an existing listener, so the current configuration alone does not
    // prove its address. On Win64 check our own IPv4 listener in the OS. Also guard every request.
#if PLATFORM_WINDOWS
    TSet<int32> ProcessListeners()
    {
        TSet<int32> Local, Other;
        DWORD Size = 0;
        TArray<uint8> Bytes;
        for (int32 Attempt = 0; Attempt < 4; ++Attempt)
        {
            const DWORD Status = ::GetExtendedTcpTable(Bytes.GetData(), &Size, false, AF_INET,
                TCP_TABLE_OWNER_PID_LISTENER, 0);
            if (Status == ERROR_INSUFFICIENT_BUFFER)
            {
                if (!Size || Size > 16 * 1024 * 1024) return {};
                Bytes.SetNumUninitialized(static_cast<int32>(Size));
                continue;
            }
            if (Status != NO_ERROR || Bytes.IsEmpty()) return {};
            const auto* Table = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID*>(Bytes.GetData());
            for (DWORD i = 0; i < Table->dwNumEntries; ++i)
            {
                const auto& Row = Table->table[i];
                if (Row.dwOwningPid != FPlatformProcess::GetCurrentProcessId()) continue;
                const int32 Port = BYTESWAP_ORDER16(static_cast<uint16>(Row.dwLocalPort));
                if (BYTESWAP_ORDER32(static_cast<uint32>(Row.dwLocalAddr)) == 0x7f000001u) Local.Add(Port);
                else Other.Add(Port);
            }
            for (const int32 Port : Other) Local.Remove(Port);
            return Local;
        }
        return {};
    }
#endif

    bool LocalListener(int32 Port)
    {
#if PLATFORM_WINDOWS
        return ProcessListeners().Contains(Port);
#else
        // The local-only config override and peer address check are enforced on every platform.
        return true;
#endif
    }

    // A temporary bind avoids logging HTTPServer errors for unavailable ports. GetPortNo()
    // returns the OS-selected port when Requested is zero. Always bind the loopback address.
    int32 AvailablePort(int32 Requested)
    {
#if !PLATFORM_WINDOWS
        // A non-Windows HTTP router can already be listening for another Dream module before
        // that module publishes discovery. Let HTTPServer resolve preferred ports directly.
        if (Requested != 0) return Requested;
#endif
        auto* System = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
        if (!System) return 0;
        auto Socket = System->CreateUniqueSocket(NAME_Stream, TEXT("DreamSFX port selection"), FNetworkProtocolTypes::IPv4);
        auto Address = System->CreateInternetAddr(FNetworkProtocolTypes::IPv4);
        Address->SetLoopbackAddress();
        Address->SetPort(Requested);
        return Socket && Socket->Bind(*Address) ? Socket->GetPortNo() : 0;
    }

    TArray<int32> SharedPorts(int32 First)
    {
        TArray<int32> Ports;
#if PLATFORM_WINDOWS
        const auto Verified = ProcessListeners();
#endif
        const FString Folder = FPaths::ProjectSavedDir() / TEXT("DreamMCP");
        TArray<FString> Files;
        IFileManager::Get().FindFiles(Files, *(Folder / TEXT("*.json")), true, false);
        for (const FString& Name : Files)
        {
            const FString File = Folder / Name;
            if (IFileManager::Get().FileSize(*File) > 8192) continue;
            TSharedPtr<FJsonObject> Record;
            FString Text, Prefix;
            int32 Port = 0, Version = 0;
            uint32 Pid = 0;
            if (FFileHelper::LoadFileToString(Text, *File) &&
                FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Record) && Record &&
                Record->TryGetNumberField(TEXT("pid"), Pid) && Pid == FPlatformProcess::GetCurrentProcessId() &&
                Record->TryGetNumberField(TEXT("protocol"), Version) && Version == ProtocolVersion &&
                Record->TryGetStringField(TEXT("route"), Prefix) && Prefix.StartsWith(TEXT("/dream/")) &&
                Record->TryGetNumberField(TEXT("port"), Port) && Port > 0 && Port <= 65535)
            {
#if PLATFORM_WINDOWS
                if (!Verified.Contains(Port)) continue;
#endif
                Ports.AddUnique(Port);
            }
        }
#if PLATFORM_WINDOWS
        // During startup the other endpoints may still be waiting for their first tick.
        for (int32 Port = First; Port <= 65535 && Port < First + 16; ++Port)
            if (Verified.Contains(Port)) Ports.AddUnique(Port);
#endif
        return Ports;
    }

    IConsoleVariable* BusyCounter()
    {
        constexpr const TCHAR* Key = TEXT("DreamMCP.BusyEndpoints");
        auto& Manager = IConsoleManager::Get();
        if (auto* Existing = Manager.FindConsoleVariable(Key)) return Existing;
        return Manager.RegisterConsoleVariable(Key, 0, TEXT("Number of DreamMCP endpoints processing work."), ECVF_Default);
    }

    uint32 ParentPid()
    {
        uint32 Id = 0;
        if (FParse::Value(FCommandLine::Get(), TEXT("-DreamMCPParentPid="), Id)) return Id;
#if PLATFORM_WINDOWS || PLATFORM_LINUX || PLATFORM_MAC
        FPlatformProcess::FProcEnumerator Processes;
        while (Processes.MoveNext())
        {
            const auto Entry = Processes.GetCurrent();
            if (Entry.GetPID() == FPlatformProcess::GetCurrentProcessId()) return Entry.GetParentPID();
        }
#endif
        return 0;
    }

    void ConfigureWindowlessHost()
    {
        // Do not save user preferences, autosaves or recent-project history from a temporary host.
        if (GConfig) GConfig->DisableFileOperations();
        if (auto* Records = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Editor.ProjectEditorRecordsFile")))
            Records->Set(*FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() /
                TEXT("DreamMCP/ProjectEditorRecords.json")), ECVF_SetByCode);
        GetMutableDefault<UEditorLoadingSavingSettings>()->bAutoSaveEnable = false;
    }

    void TickWindowlessHost()
    {
        if (!GEditor) return;
        GetMutableDefault<UEditorLoadingSavingSettings>()->bAutoSaveEnable = false;
        const FText Reason = FText::AsCultureInvariant(TEXT("DreamMCP host"));
        for (FLevelEditorViewportClient* Client : GEditor->GetLevelViewportClients())
            if (Client && !Client->HasRealtimeOverride(Reason)) Client->AddRealtimeOverride(false, Reason);
        if (auto* MaxFPS = IConsoleManager::Get().FindConsoleVariable(TEXT("t.MaxFPS")))
        {
            const float Target = AnyEndpointBusy() ? 0.f : 15.f;
            if (MaxFPS->GetFloat() != Target) MaxFPS->Set(Target, ECVF_SetByCode);
        }
    }

    bool Respond(const TWeakPtr<FProtocol>& Weak, const FHttpServerRequest& Request, const FHttpResultCallback& Complete)
    {
        auto State = Weak.Pin();
        const bool bLocal = Request.PeerAddress && Request.PeerAddress->ToString(false) == TEXT("127.0.0.1");
        FProtocolReply Reply = (bLocal && State) ? State->Handle(Request)
            : FProtocolReply::Refuse(403, TEXT("not-local"), TEXT("This endpoint accepts loopback requests only."));
        auto Response = FHttpServerResponse::Create(Json(Reply.Body), TEXT("application/json"));
        Response->Code = static_cast<EHttpServerResponseCodes>(Reply.Status);
        Complete(MoveTemp(Response));
        return true;
    }

    // Tick a single local request without blocking the HTTPServer ticker that answers it.
    // Discovery is a readiness signal. An allocated route alone cannot guarantee that the
    // engine loop is serving it, especially while an editor is loading the initial map.
    struct FHelloCheck
    {
        FUniqueSocket Socket;
        TArray<uint8> Request;
        TArray<uint8> Response;
        int32 Written = 0;
        double Deadline = 0.;
        int32 Attempts = 0;

        bool Start(int32 Port, const FString& Token)
        {
            ++Attempts;
            Deadline = FPlatformTime::Seconds() + 10.;
            ISocketSubsystem* Sockets = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
            if (!Sockets) return false;
            Socket = Sockets->CreateUniqueSocket(NAME_Stream, TEXT("DreamSFX local readiness"), FNetworkProtocolTypes::IPv4);
            const auto Address = Sockets->CreateInternetAddr(FNetworkProtocolTypes::IPv4);
            Address->SetLoopbackAddress();
            Address->SetPort(Port);
            if (!Socket || !Socket->SetNonBlocking(true) || !Socket->Connect(*Address)) return false;
            const FString Text = FString::Printf(
                TEXT("GET %s/hello HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nX-Dream-Token: %s\r\nConnection: close\r\n\r\n"),
                Route, Port, *Token);
            const FTCHARToUTF8 Utf8(*Text);
            Request.Reset();
            Request.Append(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
            Response.Reset();
            Written = 0;
            return true;
        }

        bool Ready()
        {
            if (!Socket) return false;
            if (Written < Request.Num())
            {
                if (Socket->GetConnectionState() != SCS_Connected) return false;
                int32 N = 0;
                if (Socket->Send(Request.GetData() + Written, Request.Num() - Written, N)) Written += N;
                return false;
            }
            uint32 Pending = 0;
            if (!Socket->HasPendingData(Pending) || !Pending || Pending > 16384 || Response.Num() > 16384) return false;
            uint8 Buffer[4096];
            int32 Received = 0;
            if (!Socket->Recv(Buffer, UE_ARRAY_COUNT(Buffer), Received) || Received <= 0) return false;
            Response.Append(Buffer, Received);
            const FUTF8ToTCHAR Chars(reinterpret_cast<const ANSICHAR*>(Response.GetData()), Response.Num());
            const FString Text(Chars.Length(), Chars.Get());
            FString Head, Body;
            if (!Text.Split(TEXT("\r\n\r\n"), &Head, &Body) || !Head.StartsWith(TEXT("HTTP/1.1 200")) ||
                !Body.TrimEnd().EndsWith(TEXT("}"))) return false;
            TSharedPtr<FJsonObject> Hello;
            FString Id;
            int32 Version = 0;
            return FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Body), Hello) && Hello &&
                Hello->TryGetStringField(TEXT("id"), Id) && Id == TEXT("sfx") &&
                Hello->TryGetNumberField(TEXT("protocol"), Version) && Version == ProtocolVersion;
        }
    };

    struct FService
    {
        TSharedPtr<FProtocol> State = MakeShared<FProtocol>();
        TSharedPtr<IHttpRouter> Router;
        FHttpRouteHandle Binding;
        FTSTicker::FDelegateHandle Ticker;
        FProcHandle Parent;
        int32 Port = 0;
        bool bCounted = false;
        bool bPublished = false;
        TUniquePtr<FHelloCheck> Probe = MakeUnique<FHelloCheck>();
        double ParentCheckAt = 0.;
        double ExitAt = 0.;
        const FString Path = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("DreamMCP/sfx.json"));

        bool Open(FString& Error)
        {
            const bool bRender = !IsRunningCommandlet() && !GUsingNullRHI && FApp::CanEverRender();
            const FString Token = AccessToken();
            if (Token.Contains(TEXT("\n")) || Token.Contains(TEXT("\r")) || Token.Contains(TEXT(",")) || Token.Len() > 2048)
            {
                Error = TEXT("The DreamMCP token cannot be encoded in one HTTP header.");
                return false;
            }
            if (!State->Init(Token, IsHost(), bRender, DreamSFX::Agent::Execute, Error, DreamSFX::Agent::TryRenderAsync)) return false;
            if (IsHost())
            {
                const uint32 ParentId = ParentPid();
                if (ParentId)
                {
                    Parent = FPlatformProcess::OpenProcess(ParentId);
                    if (!Parent.IsValid())
                    {
                        Error = TEXT("The DreamMCP parent process is no longer available.");
                        return false;
                    }
                }
            }

            int32 First = 47800;
            FParse::Value(FCommandLine::Get(), TEXT("-DreamMCPPort="), First);
            if (!GConfig || First <= 0 || First > 65535)
            {
                Error = TEXT("HTTPServer configuration or DreamMCPPort is invalid.");
                return false;
            }
            FHttpServerModule& Server = FHttpServerModule::Get();
            Server.StartAllListeners();
            const auto Shared = SharedPorts(First);
            Port = ChooseListener(First, Shared, AvailablePort, [&](int32 Candidate)
            {
                Router = LocalRouter(Server, Candidate);
                if (!Router || !LocalListener(Candidate)) return false;
                const TWeakPtr<FProtocol> Weak = State;
                using V = EHttpServerRequestVerbs;
                Binding = Router->BindRoute(FHttpPath(Route), V::VERB_GET | V::VERB_POST | V::VERB_PUT |
                    V::VERB_DELETE | V::VERB_OPTIONS | V::VERB_HEAD | V::VERB_PATCH | V::VERB_TRACE | V::VERB_CONNECT,
                    FHttpRequestHandler::CreateLambda([Weak](const FHttpServerRequest& Request, const FHttpResultCallback& Complete)
                    {
                        return Respond(Weak, Request, Complete);
                    }));
                return Binding.IsValid();
            });
            if (Port)
            {
                Ticker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateRaw(this, &FService::Tick));
                return true;
            }
            Error = FString::Printf(TEXT("No verified loopback listener available from port %d."), First);
            return false;
        }

        void SetBusy(bool bBusy)
        {
            if (bCounted == bBusy) return;
            if (auto* Counter = BusyCounter())
            {
                Counter->Set(FMath::Max(0, Counter->GetInt() + (bBusy ? 1 : -1)), ECVF_SetByCode);
                bCounted = bBusy;
            }
        }

        bool Publish()
        {
            const FString Temporary = Path + TEXT(".") + FGuid::NewGuid().ToString(EGuidFormats::Digits) + TEXT(".tmp");
            if (!IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), true) ||
                !FFileHelper::SaveStringToFile(Json(State->Discovery(Port)), *Temporary,
                    FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM) ||
                !IFileManager::Get().Move(*Path, *Temporary, true))
            {
                IFileManager::Get().Delete(*Temporary, false, false, true);
                return false;
            }
            UE_LOG(LogDreamSFXMCP, Display, TEXT("DreamSFX %s ready on http://127.0.0.1:%d%s"),
                IsHost() ? TEXT("host") : TEXT("editor"), Port, Route);
            return true;
        }

        bool Tick(float)
        {
            if (IsHost())
            {
                const double Now = FPlatformTime::Seconds();
                if (Parent.IsValid() && Now >= ParentCheckAt)
                {
                    ParentCheckAt = Now + 1.;
                    if (!FPlatformProcess::IsProcRunning(Parent))
                    {
                        RequestEngineExit(TEXT("DreamMCP parent exited"));
                        return false;
                    }
                }
                if (!IsRunningCommandlet()) TickWindowlessHost();
                if (State->IsClosing() && !State->IsBusy())
                {
                    if (ExitAt == 0.) ExitAt = Now + .25;
                    else if (Now >= ExitAt)
                    {
                        RequestEngineExit(TEXT("DreamSFX host shutdown"));
                        return false;
                    }
                }
            }
            if (!bPublished)
            {
                if (Probe->Ready())
                {
                    Probe.Reset();
                    bPublished = Publish();
                    if (!bPublished)
                    {
                        UE_LOG(LogDreamSFXMCP, Error, TEXT("Unable to write DreamSFX endpoint discovery in Saved/DreamMCP."));
                        if (IsHost()) RequestEngineExit(TEXT("DreamSFX discovery failed"));
                        return false;
                    }
                }
                else if (FPlatformTime::Seconds() >= Probe->Deadline)
                {
                    if (Probe->Attempts >= 6)
                    {
                        UE_LOG(LogDreamSFXMCP, Warning, TEXT("Local DreamSFX readiness check failed. No endpoint published."));
                        if (IsHost()) RequestEngineExit(TEXT("DreamSFX readiness failed"));
                        return false;
                    }
                    Probe->Start(Port, State->Discovery(Port)->GetStringField(TEXT("token")));
                }
            }
            SetBusy(State->IsBusy());
            State->Tick();
            SetBusy(State->IsBusy());
            return true;
        }

        ~FService()
        {
            if (Ticker.IsValid()) FTSTicker::GetCoreTicker().RemoveTicker(Ticker);
            if (Binding && Router) Router->UnbindRoute(Binding);
            State->Stop();
            if (Parent.IsValid()) FPlatformProcess::CloseProc(Parent);
            SetBusy(false);
            if (bPublished)
            {
                // A newly opened editor can take over from a host while the latter drains.
                FString Text;
                TSharedPtr<FJsonObject> Existing;
                uint32 Pid = 0;
                if (FFileHelper::LoadFileToString(Text, *Path) &&
                    FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Existing) && Existing &&
                    Existing->TryGetNumberField(TEXT("pid"), Pid) && Pid == FPlatformProcess::GetCurrentProcessId())
                    IFileManager::Get().Delete(*Path, false, false, true);
            }
        }
    };

    TUniquePtr<FService> Service;
    FDelegateHandle InitHandle;

    void StartEndpoint()
    {
        if (InitHandle.IsValid())
        {
            FCoreDelegates::GetOnPostEngineInit().Remove(InitHandle);
            InitHandle.Reset();
        }
        FString Error;
        Service = MakeUnique<FService>();
        if (!Service->Open(Error))
        {
            Service.Reset();
            UE_LOG(LogDreamSFXMCP, Warning, TEXT("DreamSFX endpoint not started. %s"), *Error);
        }
    }
}

bool IsHost()
{
    if (FParse::Param(FCommandLine::Get(), TEXT("DreamMCPHost"))) return true;
    FString Name;
    if (!IsRunningCommandlet() || !FParse::Value(FCommandLine::Get(), TEXT("-run="), Name)) return false;
    int32 Dot = INDEX_NONE;
    if (Name.FindLastChar(TEXT('.'), Dot)) Name.RightChopInline(Dot + 1);
    Name.RemoveFromEnd(TEXT("Commandlet"));
    return Name.StartsWith(TEXT("Dream")) && Name.EndsWith(TEXT("Host"));
}

bool IsRunning() { return Service.IsValid(); }

bool AnyEndpointBusy()
{
    const auto* Counter = BusyCounter();
    return Counter && Counter->GetInt() > 0;
}

void Startup()
{
    if (Service || InitHandle.IsValid() || FParse::Param(FCommandLine::Get(), TEXT("NoDreamMCP"))) return;
    if (IsHost())
    {
        if (!IsRunningCommandlet()) ConfigureWindowlessHost();
    }
    else if (IsRunningCommandlet() || !GIsEditor || !GetDefault<UDreamSFXMCPSettings>()->bEnableMCP)
        return;

    BusyCounter();
    if (GEngine && GEngine->IsInitialized()) StartEndpoint();
    else InitHandle = FCoreDelegates::GetOnPostEngineInit().AddStatic(&StartEndpoint);
}

void Shutdown()
{
    if (InitHandle.IsValid())
    {
        FCoreDelegates::GetOnPostEngineInit().Remove(InitHandle);
        InitHandle.Reset();
    }
    Service.Reset();
}
}
