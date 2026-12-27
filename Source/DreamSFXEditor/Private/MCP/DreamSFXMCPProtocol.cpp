#include "MCP/DreamSFXMCPProtocol.h"

#include "MCP/DreamSFXMCP.h"
#include "Agent/DreamSFXAgent.h"
#include "Algo/Count.h"
#include "HAL/PlatformProcess.h"
#include "HttpServerRequest.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/EngineVersion.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Serialization/JsonSerializer.h"

namespace DreamSFX::MCP
{
namespace
{
    // A bounded FIFO for work, and a bounded history for slow clients polling short-lived sounds.
    constexpr SIZE_T MaxActiveJobs = 16;
    constexpr int32 MaxFinishedJobs = 48;
    constexpr int32 MaxRequestBytes = 1024 * 1024;
    constexpr double HistorySeconds = 600.;

    struct FManifest
    {
        FString Version;
        TMap<FString, bool> IsLong;
        TMap<FString, TSharedPtr<FJsonObject>> Schemas;

        bool Load()
        {
            const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("DreamSFX"));
            if (!Plugin) return false;
            Version = Plugin->GetDescriptor().VersionName;
            FString Text;
            TSharedPtr<FJsonObject> Doc;
            const TArray<TSharedPtr<FJsonValue>>* Definitions = nullptr;
            int32 Protocol = 0, Schema = 0;
            FString Id, Path, PluginName;
            if (!FFileHelper::LoadFileToString(Text, *(Plugin->GetBaseDir() / TEXT("Resources/DreamMCP.json"))) ||
                !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Doc) || !Doc ||
                !Doc->TryGetNumberField(TEXT("protocol"), Protocol) || Protocol != ProtocolVersion ||
                !Doc->TryGetNumberField(TEXT("schema"), Schema) || Schema != 1 ||
                !Doc->TryGetStringField(TEXT("id"), Id) || Id != TEXT("sfx") ||
                !Doc->TryGetStringField(TEXT("plugin"), PluginName) || PluginName != TEXT("DreamSFX") ||
                !Doc->TryGetStringField(TEXT("route"), Path) || Path != Route ||
                !Doc->TryGetArrayField(TEXT("actions"), Definitions) || Definitions->IsEmpty()) return false;

            for (const auto& Value : *Definitions)
            {
                if (!Value || Value->Type != EJson::Object) return false;
                const auto& Def = Value->AsObject();
                const TSharedPtr<FJsonObject>* Args = nullptr;
                FString Name, Needs;
                bool bLong = false;
                if (!Def->TryGetStringField(TEXT("name"), Name) || Name.IsEmpty() || Schemas.Contains(Name) ||
                    !Def->TryGetStringField(TEXT("needs"), Needs) || Needs != TEXT("engine") ||
                    !Def->TryGetBoolField(TEXT("long"), bLong) ||
                    !Def->TryGetObjectField(TEXT("args"), Args)) return false;
                IsLong.Add(Name, bLong);
                Schemas.Add(Name, *Args);
            }
            return true;
        }
    };

    const FManifest* GetManifest(FString& Error)
    {
        static const TUniquePtr<FManifest> Loaded = []() -> TUniquePtr<FManifest>
        {
            auto Manifest = MakeUnique<FManifest>();
            if (!Manifest->Load()) return nullptr;
            return Manifest;
        }();
        if (!Loaded) Error = TEXT("Cannot read a compatible DreamSFX Resources/DreamMCP.json. Check the plugin installation.");
        return Loaded.Get();
    }

    // Enforce the JSON Schema subset used by this manifest. UE's TryGet* accessors can coerce strings
    // and numbers, so check EJson explicitly, including inside timelines and input maps.
    bool CheckValue(const FJsonValue& Value, const FJsonObject& Schema, const FString& Path, FString& Error)
    {
        auto Fail = [&](const FString& Why)
        {
            Error = Path + TEXT(" ") + Why;
            return false;
        };
        FString Type;
        if (!Schema.TryGetStringField(TEXT("type"), Type)) return Fail(TEXT("has no validation schema."));
        double Bound = 0.;
        if (Type == TEXT("object") && Value.Type == EJson::Object)
        {
            const auto& Object = *Value.AsObject();
            const TSharedPtr<FJsonObject>* Properties = nullptr;
            const TSharedPtr<FJsonObject>* Additional = nullptr;
            Schema.TryGetObjectField(TEXT("properties"), Properties);
            Schema.TryGetObjectField(TEXT("additionalProperties"), Additional);
            TArray<FString> Required;
            Schema.TryGetStringArrayField(TEXT("required"), Required);
            for (const FString& Name : Required)
                if (!Object.HasField(Name)) return Fail(TEXT("requires ") + Name + TEXT("."));
            if ((Schema.TryGetNumberField(TEXT("maxProperties"), Bound) && Object.Values.Num() > Bound) ||
                (Schema.TryGetNumberField(TEXT("minProperties"), Bound) && Object.Values.Num() < Bound))
                return Fail(TEXT("has an invalid number of inputs."));

            for (const auto& Pair : Object.Values)
            {
                const FString Name(*Pair.Key);
                const TSharedPtr<FJsonObject>* Field = nullptr;
                if (!Properties || !(*Properties)->TryGetObjectField(Name, Field)) Field = Additional;
                if (!Field || Name.IsEmpty() || !Pair.Value) return Fail(TEXT("has an unknown field '") + Name + TEXT("'."));
                if (!CheckValue(*Pair.Value, **Field, Path + TEXT(".") + Name, Error)) return false;
            }
            return true;
        }
        if (Type == TEXT("array") && Value.Type == EJson::Array)
        {
            const auto& Array = Value.AsArray();
            if ((Schema.TryGetNumberField(TEXT("maxItems"), Bound) && Array.Num() > Bound) ||
                (Schema.TryGetNumberField(TEXT("minItems"), Bound) && Array.Num() < Bound))
                return Fail(TEXT("has an invalid number of entries."));
            const TSharedPtr<FJsonObject>* Item = nullptr;
            if (!Schema.TryGetObjectField(TEXT("items"), Item)) return Fail(TEXT("has no element schema."));
            for (int32 Index = 0; Index < Array.Num(); ++Index)
            {
                if (!Array[Index]) return Fail(TEXT("has a missing element."));
                if (!CheckValue(*Array[Index], **Item, Path + FString::Printf(TEXT("[%d]"), Index), Error)) return false;
            }
            return true;
        }
        if (Type == TEXT("string") && Value.Type == EJson::String)
        {
            const FString String = Value.AsString();
            if (Schema.TryGetNumberField(TEXT("minLength"), Bound) && String.TrimStartAndEnd().Len() < Bound)
                return Fail(TEXT("cannot be empty."));
            TArray<FString> Enum;
            if (Schema.TryGetStringArrayField(TEXT("enum"), Enum) && !Enum.Contains(String))
                return Fail(TEXT("must be one of ") + FString::Join(Enum, TEXT(", ")) + TEXT("."));
            return true;
        }
        if (Type == TEXT("boolean") && Value.Type == EJson::Boolean) return true;
        if ((Type == TEXT("number") || Type == TEXT("integer")) && Value.Type == EJson::Number)
        {
            const double Number = Value.AsNumber();
            if (!FMath::IsFinite(Number)) return Fail(TEXT("must be finite."));
            if (Type == TEXT("integer") && FMath::FloorToDouble(Number) != Number) return Fail(TEXT("must be an integer."));
            if (Schema.TryGetNumberField(TEXT("minimum"), Bound) && Number < Bound)
                return Fail(FString::Printf(TEXT("must be at least %g."), Bound));
            if (Schema.TryGetNumberField(TEXT("maximum"), Bound) && Number > Bound)
                return Fail(FString::Printf(TEXT("must be at most %g."), Bound));
            if (Schema.TryGetNumberField(TEXT("exclusiveMinimum"), Bound) && Number <= Bound)
                return Fail(FString::Printf(TEXT("must exceed %g."), Bound));
            return true;
        }
        return Fail(TEXT("must have JSON type ") + Type + TEXT("."));
    }
}

bool Validate(const FString& Action, const FObject& Args, FString& Error)
{
    Error.Reset();
    const FManifest* Manifest = GetManifest(Error);
    if (!Manifest) return false;
    const auto* Schema = Manifest->Schemas.Find(Action);
    if (!Schema)
    {
        Error = TEXT("Unknown DreamSFX action.");
        return false;
    }
    if (!CheckValue(FJsonValueObject(Args), **Schema, Action, Error)) return false;
    if (Action == TEXT("check"))
    {
        bool bAll = false;
        Args->TryGetBoolField(TEXT("all"), bAll);
        if (bAll == Args->HasField(TEXT("id"))) Error = TEXT("check requires either id or all=true.");
    }
    if (Action == TEXT("capture"))
    {
        const FString Op = Args->GetStringField(TEXT("op"));
        if (Op != TEXT("start") && Args->HasField(TEXT("seconds")))
            Error = TEXT("capture.seconds is only valid when starting a recording.");
        if (Op != TEXT("stop") && (Args->HasField(TEXT("expect")) || Args->HasField(TEXT("windowMs"))))
            Error = TEXT("capture.expect and capture.windowMs are checked on stop. Supply them with op=stop.");
    }
    if ((Action == TEXT("bake") || Action == TEXT("import")) && Args->HasField(TEXT("lowpassHz")))
    {
        bool bPlayer = false;
        if (!Args->TryGetBoolField(TEXT("player"), bPlayer) || !bPlayer)
            Error = Action + TEXT(".lowpassHz requires player=true.");
    }
    return Error.IsEmpty();
}

FProtocolReply FProtocolReply::Refuse(int32 Status, const TCHAR* Reason, const FString& Summary)
{
    FObject Body = MakeShared<FJsonObject>();
    Body->SetBoolField(TEXT("ok"), false);
    Body->SetStringField(TEXT("outcome"), TEXT("refused"));
    Body->SetStringField(TEXT("reason"), Reason);
    Body->SetStringField(TEXT("summary"), Summary.Left(1500).Replace(TEXT("\r"), TEXT(" ")).Replace(TEXT("\n"), TEXT(" ")));
    Body->SetObjectField(TEXT("data"), MakeShared<FJsonObject>());
    for (const TCHAR* Key : {TEXT("diagnostics"), TEXT("writes"), TEXT("artifacts"), TEXT("next")})
        Body->SetArrayField(Key, TArray<TSharedPtr<FJsonValue>>());
    return {Status, Body};
}

bool FProtocol::Init(FString InToken, bool bInHost, bool bInRender, FExecute InExecute, FString& Error, FTryAsync InAsync)
{
    const FManifest* Manifest = GetManifest(Error);
    if (!Manifest) return false;
    if (InToken.IsEmpty() || !InExecute)
    {
        Error = TEXT("The DreamSFX endpoint requires a token and an action dispatcher.");
        return false;
    }
    Version = Manifest->Version;
    Actions = Manifest->IsLong;
    Token = MoveTemp(InToken);
    bHost = bInHost;
    bRender = bInRender;
    Execute = MoveTemp(InExecute);
    TryAsync = MoveTemp(InAsync);
    return true;
}

FObject FProtocol::Identity() const
{
    FObject Object = MakeShared<FJsonObject>();
    Object->SetNumberField(TEXT("protocol"), ProtocolVersion);
    Object->SetStringField(TEXT("id"), TEXT("sfx"));
    Object->SetStringField(TEXT("plugin"), Version);
    Object->SetStringField(TEXT("engine"), FEngineVersion::Current().ToString(EVersionComponent::Patch));
    Object->SetStringField(TEXT("mode"), bHost ? TEXT("host") : TEXT("editor"));
    Object->SetBoolField(TEXT("render"), bRender);
    Object->SetField(TEXT("ws"), MakeShared<FJsonValueNull>());
    return Object;
}

FObject FProtocol::Discovery(int32 Port) const
{
    FObject Object = Identity();
    Object->SetNumberField(TEXT("pid"), FPlatformProcess::GetCurrentProcessId());
    Object->SetNumberField(TEXT("port"), Port);
    Object->SetStringField(TEXT("token"), Token);
    Object->SetStringField(TEXT("route"), Route);
    Object->SetStringField(TEXT("startedAt"), FDateTime::UtcNow().ToIso8601());
    return Object;
}

FProtocolReply FProtocol::Handle(const FHttpServerRequest& Request)
{
    check(IsInGameThread());
    int32 Credentials = 0;
    bool bAuthenticated = false;
    for (const auto& Header : Request.Headers)
    {
        if (Header.Key.Equals(TEXT("Origin"), ESearchCase::IgnoreCase))
            return FProtocolReply::Refuse(403, TEXT("origin"), TEXT("Browser requests are not accepted."));
        if (Header.Key.Equals(TEXT("X-Dream-Token"), ESearchCase::IgnoreCase))
        {
            Credentials += Header.Value.Num();
            bAuthenticated = Header.Value.Num() == 1 && Header.Value[0].Equals(Token, ESearchCase::CaseSensitive);
        }
    }
    if (!bAuthenticated || Credentials != 1)
        return FProtocolReply::Refuse(401, TEXT("bad-token"), TEXT("Use the current DreamSFX discovery file."));

    FString Path = Request.FullPath.GetPath();
    if (!Path.RemoveFromStart(Route, ESearchCase::CaseSensitive)) Path.Empty();
    const bool bGet = Request.Verb == EHttpServerRequestVerbs::VERB_GET;
    const bool bPost = Request.Verb == EHttpServerRequestVerbs::VERB_POST;
    auto WrongVerb = [] { return FProtocolReply::Refuse(405, TEXT("method"), TEXT("Wrong HTTP method.")); };
    if (Path == TEXT("/hello"))
    {
        if (!bGet) return WrongVerb();
        FObject Hello = Identity();
        Hello->SetBoolField(TEXT("busy"), IsBusy());
        TArray<TSharedPtr<FJsonValue>> Names;
        for (const auto& Item : Actions) Names.Add(MakeShared<FJsonValueString>(Item.Key));
        Hello->SetArrayField(TEXT("actions"), MoveTemp(Names));
        return {200, Hello};
    }
    if (Path == TEXT("/call"))
    {
        if (!bPost) return WrongVerb();
        if (bClosing) return FProtocolReply::Refuse(503, TEXT("stopping"), TEXT("The DreamSFX host is stopping."));
        return Call(Request.Body);
    }
    if (Path == TEXT("/shutdown"))
    {
        if (!bPost) return WrongVerb();
        if (!bHost) return FProtocolReply::Refuse(403, TEXT("editor"), TEXT("Only a background host can be shut down."));
        RequestClose();
        FObject Ack = MakeShared<FJsonObject>();
        Ack->SetBoolField(TEXT("ok"), true);
        return {200, Ack};
    }
    if (Path.RemoveFromStart(TEXT("/jobs/"), ESearchCase::CaseSensitive))
    {
        const bool bCancel = Path.RemoveFromEnd(TEXT("/cancel"), ESearchCase::CaseSensitive);
        if (bCancel ? !bPost : !bGet) return WrongVerb();
        return JobRequest(Path, bCancel);
    }
    return FProtocolReply::Refuse(404, TEXT("not-found"), TEXT("Unknown DreamSFX route."));
}

FProtocolReply FProtocol::Call(const TArray<uint8>& Body)
{
    if (Body.Num() > MaxRequestBytes)
        return FProtocolReply::Refuse(413, TEXT("bad-request"), TEXT("A call may contain at most 1 MiB."));
    auto BadRequest = [] { return FProtocolReply::Refuse(400, TEXT("bad-request"), TEXT("Expected {id, action, args} as a JSON object.")); };
    if (Body.IsEmpty()) return BadRequest();
    const FUTF8ToTCHAR Decoded(reinterpret_cast<const ANSICHAR*>(Body.GetData()), Body.Num());
    const FString Text(Decoded.Length(), Decoded.Get());

    // Bound nesting before allocating the DOM. None of the documented actions needs more than 6 levels.
    const auto Reader = TJsonReaderFactory<>::Create(Text);
    EJsonNotation TokenType;
    int32 Depth = 0;
    while (Reader->ReadNext(TokenType))
    {
        if (TokenType == EJsonNotation::ObjectStart || TokenType == EJsonNotation::ArrayStart)
        {
            if (++Depth > 12) return BadRequest();
        }
        if (TokenType == EJsonNotation::ObjectEnd || TokenType == EJsonNotation::ArrayEnd) --Depth;
        if (TokenType == EJsonNotation::Error) return BadRequest();
    }
    TSharedPtr<FJsonObject> Request;
    const TSharedPtr<FJsonObject>* Args = nullptr;
    FString Id, Action;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Request) || !Request ||
        !Request->HasTypedField<EJson::String>(TEXT("id")) || !Request->TryGetStringField(TEXT("id"), Id) ||
        Id.IsEmpty() || Id.Len() > 256 ||
        !Request->HasTypedField<EJson::String>(TEXT("action")) || !Request->TryGetStringField(TEXT("action"), Action) ||
        !Request->TryGetObjectField(TEXT("args"), Args)) return BadRequest();

    const bool* bLong = Actions.Find(Action);
    if (!bLong) return FProtocolReply::Refuse(404, TEXT("unknown-action"), TEXT("Unknown action. Ask dream_sfx for help."));
    FString Error;
    if (!Validate(Action, Args->ToSharedRef(), Error)) return FProtocolReply::Refuse(400, TEXT("bad-args"), Error);

    if (!*bLong)
    {
        if (bExecuting) return FProtocolReply::Refuse(409, TEXT("busy"), TEXT("Retry after the current action finishes."));
        TGuardValue<bool> InAction(bExecuting, true);
        return {200, Execute(Action, Args->ToSharedRef())};
    }
    if (Algo::CountIf(Jobs, [](const auto& Job){ return !Job->Result; }) >= MaxActiveJobs)
        return FProtocolReply::Refuse(429, TEXT("queue-full"), TEXT("Wait for a pending DreamSFX job before queuing more."));

    TSharedRef<FJob> Job = MakeShared<FJob>();
    Job->Id = FGuid::NewGuid().ToString(EGuidFormats::Digits);
    Job->Action = Action;
    Job->Args = *Args;
    Jobs.Add(Job);
    FObject Reply = MakeShared<FJsonObject>();
    Reply->SetStringField(TEXT("id"), Id);
    Reply->SetStringField(TEXT("job"), Job->Id);
    return {202, Reply};
}

FProtocolReply FProtocol::JobRequest(const FString& Id, bool bCancel)
{
    const auto* Found = Jobs.FindByPredicate([&](const auto& Job){ return Job->Id == Id; });
    if (!Found) return FProtocolReply::Refuse(404, TEXT("unknown-job"), TEXT("No such job in this process."));
    FJob& Job = **Found;
    FObject Reply = MakeShared<FJsonObject>();
    Reply->SetStringField(TEXT("job"), Id);
    if (bCancel)
    {
        const bool bAccepted = Cancel(Job);
        Reply->SetBoolField(TEXT("cancelled"), bAccepted);
        if (bAccepted && !Job.Result) Reply->SetBoolField(TEXT("pending"), true);
    }
    else
    {
        if (Job.Result) Reply->SetObjectField(TEXT("result"), Job.Result);
        const double Progress = Job.Progress ? FMath::Clamp(Job.Progress->Percent.Load(), 0, 99) / 100. : 0.;
        Reply->SetNumberField(TEXT("progress"), Job.Result ? 1. : Progress);
    }
    Reply->SetStringField(TEXT("state"), Job.State);
    return {200, Reply};
}

bool FProtocol::IsBusy() const
{
    return bExecuting || Jobs.ContainsByPredicate([](const auto& Job){ return !Job->Result; });
}

FProtocol::~FProtocol()
{
    Stop();
}

bool FProtocol::Cancel(FJob& Job)
{
    if (Job.Result) return false;
    if (Job.Render.IsValid())
    {
        if (Job.Render.IsReady())
        {
            PollRender(Job);
            return false;
        }
        // A pure render can be cancelled without rolling back a project write. Its queue slot
        // remains occupied until the worker finishes. A successful race cannot replace cancellation.
        return Job.Progress->RequestCancel();
    }
    if (bExecuting && Job.State != TEXT("queued")) return false;
    Finish(Job, FProtocolReply::Refuse(200, TEXT("cancelled"), TEXT("Cancelled before execution.")).Body, TEXT("cancelled"));
    return true;
}

void FProtocol::RequestClose()
{
    bClosing = true;
    for (const auto& Job : Jobs) Cancel(*Job);
}

void FProtocol::Stop()
{
    RequestClose();
    // TryAsync must never wait for the game thread. No worker may still be running plugin
    // code after the editor has unbound its HTTP route and unloaded this module.
    for (const auto& Job : Jobs)
        if (Job->Render.IsValid()) Job->Render.Wait();
    Jobs.Reset();
}

void FProtocol::PollRender(FJob& Job)
{
    if (!Job.Render.IsReady()) return;
    const FObject Result = Job.Render.Consume();
    if (Job.Progress->bCancel.Load())
        Finish(Job, FProtocolReply::Refuse(200, TEXT("cancelled"), TEXT("The offline render was cancelled.")).Body, TEXT("cancelled"));
    else
        Complete(Job, Result);
}

void FProtocol::Tick()
{
    check(IsInGameThread());
    if (bExecuting) return;
    Prune();
    const auto* Found = Jobs.FindByPredicate([](const auto& Job){ return !Job->Result; });
    if (!Found) return;
    // Publish queued/running before the actual game-thread operation. It can still be cancelled up
    // to this boundary. A synchronous asset save is never interrupted or reported as cancelled.
    const TSharedRef<FJob> Job = *Found;
    if (Job->State == TEXT("queued"))
    {
        Job->State = TEXT("running");
        return;
    }
    if (Job->Render.IsValid())
    {
        PollRender(*Job);
        return;
    }
    TGuardValue<bool> InAction(bExecuting, true);
    if (TryAsync && (Job->Action == TEXT("render") || Job->Action == TEXT("verify")))
    {
        const FProgress Progress = MakeShared<DreamSFX::Agent::FRenderProgress>();
        Job->Render = TryAsync(Job->Action, Job->Args.ToSharedRef(), Progress);
        if (Job->Render.IsValid())
        {
            Job->Progress = Progress;
            PollRender(*Job);
            return;
        }
    }
    Complete(*Job, Execute(Job->Action, Job->Args.ToSharedRef()));
}

void FProtocol::Complete(FJob& Job, FObject Result)
{
    FString Outcome;
    Result->TryGetStringField(TEXT("outcome"), Outcome);
    Finish(Job, Result, Outcome == TEXT("engine-error") ? TEXT("failed") : TEXT("done"));
}

void FProtocol::Finish(FJob& Job, FObject Result, const TCHAR* State)
{
    Job.Args.Reset();
    Job.Progress.Reset();
    Job.Result = Result;
    Job.State = State;
    Job.FinishedAt = FPlatformTime::Seconds();
}

void FProtocol::Prune()
{
    const double Cutoff = FPlatformTime::Seconds() - HistorySeconds;
    int32 Retained = 0;
    for (int32 Index = Jobs.Num() - 1; Index >= 0; --Index)
    {
        const FJob& Job = *Jobs[Index];
        if (Job.Result && (Job.FinishedAt < Cutoff || ++Retained > MaxFinishedJobs))
            Jobs.RemoveAt(Index, 1, EAllowShrinking::No);
    }
}
}
