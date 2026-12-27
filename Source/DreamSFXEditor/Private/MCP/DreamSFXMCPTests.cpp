#include "MCP/DreamSFXMCPProtocol.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "MCP/DreamSFXMCP.h"
#include "Agent/DreamSFXAgent.h"
#include "Async/Async.h"
#include "HAL/PlatformProcess.h"
#include "MCP/DreamSFXMCPPorts.h"
#include "HttpServerRequest.h"
#include "Misc/AutomationTest.h"
#include "Serialization/JsonSerializer.h"

namespace DreamSFX::MCP::Tests
{
    namespace
    {
        constexpr const TCHAR* Credential = TEXT("ephemeral-DreamSFX-test");
        using Verb = EHttpServerRequestVerbs;

        FHttpServerRequest Request(Verb Method, const FString& Suffix, const FString& Text = {})
        {
            FHttpServerRequest R;
            R.FullPath.SetPath(FString(Route) + Suffix);
            R.Verb = Method;
            R.Headers.Add(TEXT("X-Dream-Token"), TArray<FString>{FString(Credential)});
            if (!Text.IsEmpty())
            {
                const FTCHARToUTF8 Utf8(*Text);
                R.Body.Append(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
            }
            return R;
        }

        FProtocolReply Call(FProtocol& Endpoint, const FString& Action, const FString& Args)
        {
            const FString Body = FString::Printf(TEXT(R"({"id":"request-1","action":"%s","args":%s})"), *Action, *Args);
            return Endpoint.Handle(Request(Verb::VERB_POST, TEXT("/call"), Body));
        }

        FObject Success(const FString&, const FObject&)
        {
            FObject Answer = MakeShared<FJsonObject>();
            Answer->SetBoolField(TEXT("ok"), true);
            Answer->SetStringField(TEXT("outcome"), TEXT("ok"));
            return Answer;
        }
    }

    IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDreamSFXPortSelectionTest, "DreamSFX.MCP.ListenerSelection",
        EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

    bool FDreamSFXPortSelectionTest::RunTest(const FString&)
    {
        const TArray<int32> Shared{47803};
        const TArray<int32> Empty;
        int32 Requests = 0;
        auto Available = [&](int32 Requested)
        {
            ++Requests;
            return Requested == 0 ? 20937 : Requested;
        };
        auto Accept = [](int32) { return true; };
        TestEqual(TEXT("Reuse an existing sibling port before opening a new one"),
            ChooseListener(47800, Shared, Available, Accept), 47803);
        TestEqual(TEXT("No local allocation on shared listener"), Requests, 0);
        TestEqual(TEXT("Try the next preferred port on conflict"),
            ChooseListener(47800, Empty, Available, [](int32 Port){ return Port > 47800; }), 47801);

        int32 Attempt = 0;
        auto BlockedRange = [&](int32 Requested) { return Requested == 0 ? 20937 + Attempt++ : 0; };
        TestEqual(TEXT("OS-selected fallback after all 16 preferred ports were occupied"),
            ChooseListener(47800, Empty, BlockedRange, Accept), 20937);
        TestEqual(TEXT("Retry if another process won the ephemeral port race"),
            ChooseListener(65535, Empty, BlockedRange, [](int32 Port){ return Port == 20939; }), 20939);
        TestEqual(TEXT("Never publish a failed bind"),
            ChooseListener(47800, Shared, BlockedRange, [](int32){ return false; }), 0);
        return !HasAnyErrors();
    }

    IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDreamSFXMCPProtocolTest, "DreamSFX.MCP.Protocol",
        EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

    bool FDreamSFXMCPProtocolTest::RunTest(const FString&)
    {
        FString Error;
        FProtocol Editor;
        if (!TestTrue(TEXT("Load installed manifest"), Editor.Init(Credential, false, true, Success, Error)))
        {
            AddError(Error);
            return false;
        }
        const auto Get = Request(Verb::VERB_GET, TEXT("/hello"));
        const auto Hello = Editor.Handle(Get);
        TestEqual(TEXT("GET hello"), Hello.Status, 200);
        TestEqual(TEXT("Protocol version"), Hello.Body->GetIntegerField(TEXT("protocol")), 1);
        TestEqual(TEXT("ID"), Hello.Body->GetStringField(TEXT("id")), FString(TEXT("sfx")));
        TestEqual(TEXT("Editor mode"), Hello.Body->GetStringField(TEXT("mode")), FString(TEXT("editor")));
        TestFalse(TEXT("No credential in hello"), Hello.Body->HasField(TEXT("token")));
        TestTrue(TEXT("Installed action set"), Hello.Body->GetArrayField(TEXT("actions")).Num() >= 14);
        const auto Discovery = Editor.Discovery(47800);
        TestEqual(TEXT("Discovery route"), Discovery->GetStringField(TEXT("route")), FString(Route));
        TestTrue(TEXT("Token in local discovery only"), Discovery->HasField(TEXT("token")));
        TestFalse(TEXT("No job at startup"), Hello.Body->GetBoolField(TEXT("busy")));
        FHttpServerRequest Bad = Get;
        Bad.Headers.Empty();
        TestEqual(TEXT("Missing credentials"), Editor.Handle(Bad).Status, 401);
        Bad.Headers.Add(TEXT("x-dream-token"), TArray<FString>{TEXT("incorrect")});
        TestEqual(TEXT("Wrong credentials"), Editor.Handle(Bad).Status, 401);
        Bad = Get;
        Bad.Headers.Add(TEXT("oRiGin"), TArray<FString>{TEXT("null")});
        TestEqual(TEXT("Reject browser"), Editor.Handle(Bad).Status, 403);
        Bad = Get;
        Bad.Headers[TEXT("X-Dream-Token")].Add(Credential);
        TestEqual(TEXT("Reject duplicate credentials"), Editor.Handle(Bad).Status, 401);
        TestEqual(TEXT("Reject wrong method"), Editor.Handle(Request(Verb::VERB_GET, TEXT("/call"))).Status, 405);
        TestEqual(TEXT("Missing path"), Editor.Handle(Request(Verb::VERB_GET, TEXT("/hello/missing"))).Status, 404);
        TestEqual(TEXT("Empty body"), Editor.Handle(Request(Verb::VERB_POST, TEXT("/call"))).Status, 400);
        TestEqual(TEXT("Unknown action"), Call(Editor, TEXT("unknown"), TEXT("{}")).Status, 404);
        TestEqual(TEXT("Unknown job"), Editor.Handle(Request(Verb::VERB_GET, TEXT("/jobs/missing"))).Status, 404);
        TestEqual(TEXT("Short inspect"), Call(Editor, TEXT("inspect"), TEXT("{}")).Status, 200);
        TestEqual(TEXT("Editor never exits"), Editor.Handle(Request(Verb::VERB_POST, TEXT("/shutdown"))).Status, 403);
        TestFalse(TEXT("Editor not closing"), Editor.IsClosing());
        FProtocol Host;
        if (!TestTrue(TEXT("Host startup"), Host.Init(Credential, true, false, Success, Error))) return false;
        TestFalse(TEXT("No RHI required for audio"), Host.Handle(Get).Body->GetBoolField(TEXT("render")));
        TestEqual(TEXT("Host accepts shutdown"), Host.Handle(Request(Verb::VERB_POST, TEXT("/shutdown"))).Status, 200);
        TestTrue(TEXT("Host closing"), Host.IsClosing());
        TestEqual(TEXT("No calls after shutdown"), Call(Host, TEXT("inspect"), TEXT("{}")).Status, 503);
        return !HasAnyErrors();
    }

    IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDreamSFXMCPSchemaTest, "DreamSFX.MCP.Schema",
        EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

    bool FDreamSFXMCPSchemaTest::RunTest(const FString&)
    {
        FProtocol Protocol;
        FString Error;
        if (!TestTrue(TEXT("Init"), Protocol.Init(Credential, false, false, Success, Error))) return false;
        auto Check = [&](const TCHAR* Name, const TCHAR* Action, const TCHAR* Json, bool bExpected)
        {
            TSharedPtr<FJsonObject> Args;
            if (!TestTrue(TEXT("Test request parses"), FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(FString(Json)), Args) && Args))
                return;
            TestEqual(Name, Validate(Action, Args.ToSharedRef(), Error), bExpected);
            const auto Reply = Call(Protocol, Action, Json);
            TestEqual(Name, Reply.Status < 300, bExpected);
            if (!bExpected)
            {
                TestTrue(TEXT("Diagnostic supplied"), !Error.IsEmpty());
                TestEqual(TEXT("Invalid arguments"), Reply.Status, 400);
                TestEqual(TEXT("Invalid argument code"), Reply.Body->GetStringField(TEXT("reason")), FString(TEXT("bad-args")));
            }
        };
        Check(TEXT("Search"), TEXT("find"), TEXT(R"({"query":"水池","limit":2,"library":"both"})"), true);
        Check(TEXT("Search SoundWave assets"), TEXT("find"), TEXT(R"({"library":"waves","query":"/Game/Audio"})"), true);
        Check(TEXT("Fractional count"), TEXT("find"), TEXT(R"({"limit":1.5})"), false);
        Check(TEXT("Unknown field"), TEXT("describe"), TEXT(R"({"id":"test","force":true})"), false);
        Check(TEXT("Check all"), TEXT("check"), TEXT(R"({"all":true})"), true);
        Check(TEXT("Ambiguous check"), TEXT("check"), TEXT(R"({"all":true,"id":"test"})"), false);
        Check(TEXT("Missing selector"), TEXT("check"), TEXT("{}"), false);
        Check(TEXT("Bad library"), TEXT("build"), TEXT(R"({"id":"x","library":"both"})"), false);
        Check(TEXT("Ambient loop bake"), TEXT("bake"), TEXT(R"({"id":"x","trimStartMs":300,"loopCrossfadeMs":220})"), true);
        Check(TEXT("Negative start trim"), TEXT("bake"), TEXT(R"({"id":"x","trimStartMs":-1})"), false);
        Check(TEXT("Oversized loop blend"), TEXT("bake"), TEXT(R"({"id":"x","loopCrossfadeMs":2001})"), false);
        Check(TEXT("Validate cue by default"), TEXT("compose"), TEXT(R"({"file":"DSFX/Cues/hit.json"})"), true);
        Check(TEXT("Explicit cue write"), TEXT("compose"), TEXT(R"({"file":"DSFX/Cues/hit.json","validateOnly":false})"), true);
        Check(TEXT("No implicit cue write"), TEXT("compose"), TEXT(R"({"file":"DSFX/Cues/hit.json","validateOnly":"false"})"), false);
        Check(TEXT("Missing cue path"), TEXT("compose"), TEXT("{}"), false);
        Check(TEXT("Import PCM WAV"), TEXT("import"), TEXT(R"({"file":"DSFX/Waves/drop.wav","name":"drops","player":true,"lowpassHz":1420})"), true);
        Check(TEXT("Missing import path"), TEXT("import"), TEXT(R"({"name":"drops"})"), false);
        Check(TEXT("Import without player pin"), TEXT("import"), TEXT(R"({"file":"DSFX/Waves/drop.wav","name":"drops","lowpassHz":1500})"), false);
        Check(TEXT("Wave path"), TEXT("wrap"), TEXT(R"({"wave":"/Game/W.W","lowpassHz":500})"), true);
        Check(TEXT("Only player has filter"), TEXT("bake"), TEXT(R"({"id":"x","lowpassHz":1000})"), false);
        Check(TEXT("Player"), TEXT("bake"), TEXT(R"({"id":"x","player":true,"lowpassHz":1200})"), true);
        Check(TEXT("Nested timeline"), TEXT("verify"), TEXT(R"({"id":"x","changes":[{"ms":0,"values":{"flow":0.7}}],"expect":[{"ms":[12,48],"silent":false}]})"), true);
        Check(TEXT("Unknown nested key"), TEXT("verify"), TEXT(R"({"id":"x","changes":[{"ms":0,"value":{}}]})"), false);
        Check(TEXT("No coercion"), TEXT("render"), TEXT(R"({"id":"x","inputs":{"x":"0.4"}})"), false);
        Check(TEXT("A/B overrides"), TEXT("render"), TEXT(R"({"id":"x","compareInputs":{"flow":0.25}})"), true);
        Check(TEXT("Empty window expectations"), TEXT("verify"), TEXT(R"({"id":"x","expect":[]})"), false);
        Check(TEXT("Empty voice expectations"), TEXT("verify"), TEXT(R"({"id":"x","expectStarts":{}})"), false);
        Check(TEXT("Cancellation assertion"), TEXT("verify"), TEXT(R"({"id":"x","expectStarts":{"roar":0}})"), true);
        Check(TEXT("Fractional voice count"), TEXT("verify"), TEXT(R"({"id":"x","expectStarts":{"roar":0.5}})"), false);
        Check(TEXT("Out of range voice count"), TEXT("verify"), TEXT(R"({"id":"x","expectStarts":{"roar":2147483648}})"), false);
        Check(TEXT("Sample rate bound"), TEXT("render"), TEXT(R"({"id":"x","sampleRate":99999})"), false);
        Check(TEXT("Window pair"), TEXT("verify"), TEXT(R"({"expect":[{"ms":[12]}]})"), false);
        Check(TEXT("Instance ID"), TEXT("instance"), TEXT(R"({"id":"x"})"), false);
        Check(TEXT("Profile Wave"), TEXT("profile"), TEXT(R"({"id":"x","wave":"/Game/W.W"})"), true);
        Check(TEXT("Short capture"), TEXT("capture"), TEXT(R"({"op":"status"})"), true);
        Check(TEXT("Check recording"), TEXT("capture"), TEXT(R"({"op":"stop","windowMs":50,"expect":[{"ms":[0,450],"silent":true}]})"), true);
        Check(TEXT("Bounded capture"), TEXT("capture"), TEXT(R"({"op":"start","seconds":50})"), false);
        Check(TEXT("No ignored start assertions"), TEXT("capture"), TEXT(R"({"op":"start","expect":[{"ms":[0,100],"silent":true}]})"), false);
        Check(TEXT("No ignored status measurement"), TEXT("capture"), TEXT(R"({"op":"status","windowMs":25})"), false);
        Check(TEXT("No ignored stop duration"), TEXT("capture"), TEXT(R"({"op":"stop","seconds":2})"), false);
        return !HasAnyErrors();
    }

    IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDreamSFXMCPJobsTest, "DreamSFX.MCP.Jobs",
        EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

    bool FDreamSFXMCPJobsTest::RunTest(const FString&)
    {
        FProtocol Endpoint;
        FString Error;
        int32 Calls = 0;
        auto NoWrites = [&](const FString& Action, const FObject& Args)
        {
            ++Calls;
            auto Result = Success(Action, Args);
            if (Action == TEXT("build")) Result->SetStringField(TEXT("outcome"), TEXT("engine-error"));
            return Result;
        };
        if (!TestTrue(TEXT("Init"), Endpoint.Init(Credential, false, false, NoWrites, Error))) return false;
        auto Start = [&](const TCHAR* Action)
        {
            const auto Reply = Call(Endpoint, Action, TEXT(R"({"id":"test"})"));
            TestEqual(TEXT("Async accepted"), Reply.Status, 202);
            return FString(TEXT("/jobs/")) + Reply.Body->GetStringField(TEXT("job"));
        };
        auto State = [&](const FString& Job)
        {
            return Endpoint.Handle(Request(Verb::VERB_GET, Job)).Body->GetStringField(TEXT("state"));
        };
        auto Cancel = [&](const FString& Job)
        {
            return Endpoint.Handle(Request(Verb::VERB_POST, Job + TEXT("/cancel"))).Body->GetBoolField(TEXT("cancelled"));
        };
        const FString First = Start(TEXT("verify"));
        const FString Second = Start(TEXT("bake"));
        TestTrue(TEXT("Distinct job IDs"), First != Second);
        TestTrue(TEXT("Busy after enqueue"), Endpoint.IsBusy());
        TestEqual(TEXT("Not inline"), Calls, 0);
        TestEqual(TEXT("Queued"), State(First), FString(TEXT("queued")));
        TestTrue(TEXT("Cancel queued write"), Cancel(Second));
        Endpoint.Tick();
        TestEqual(TEXT("Running"), State(First), FString(TEXT("running")));
        TestTrue(TEXT("Cancel before dispatch"), Cancel(First));
        Endpoint.Tick();
        TestEqual(TEXT("No cancelled execution"), Calls, 0);
        TestEqual(TEXT("Cancelled"), State(Second), FString(TEXT("cancelled")));
        TestFalse(TEXT("No pending job"), Endpoint.IsBusy());
        const FString Third = Start(TEXT("describe"));
        const FString Fourth = Start(TEXT("build"));
        Endpoint.Tick();
        Endpoint.Tick();
        TestEqual(TEXT("Exactly one execution"), Calls, 1);
        TestEqual(TEXT("Completed"), State(Third), FString(TEXT("done")));
        TestFalse(TEXT("Cannot cancel terminal job"), Cancel(Third));
        TestTrue(TEXT("Result retained"), Endpoint.Handle(Request(Verb::VERB_GET, Third)).Body->HasField(TEXT("result")));
        Endpoint.Tick();
        Endpoint.Tick();
        TestEqual(TEXT("Failed"), State(Fourth), FString(TEXT("failed")));
        TestFalse(TEXT("Idle after failure"), Endpoint.IsBusy());
        return !HasAnyErrors();
    }
    IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDreamSFXMCPAsyncTest, "DreamSFX.MCP.AsyncRendering",
        EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

    bool FDreamSFXMCPAsyncTest::RunTest(const FString&)
    {
        FProtocol Endpoint;
        FString Error;
        TUniquePtr<TPromise<FObject>> Gate;
        TSharedPtr<DreamSFX::Agent::FRenderProgress> Active;
        int32 SyncCalls = 0, AsyncCalls = 0;
        auto Sync = [&](const FString& Action, const FObject& Args)
        {
            ++SyncCalls;
            return Success(Action, Args);
        };
        auto TryWorker = [&](const FString& Action, const FObject& Args, const FProgress& Progress)
        {
            ++AsyncCalls;
            if (Args->HasField(TEXT("backend"))) return TFuture<FObject>();
            if (Action == TEXT("verify"))
            {
                TPromise<FObject> Ready;
                auto Future = Ready.GetFuture();
                Ready.SetValue(Success(Action, Args));
                return Future;
            }
            Active = Progress;
            Gate = MakeUnique<TPromise<FObject>>();
            return Gate->GetFuture();
        };
        if (!TestTrue(TEXT("Async init"), Endpoint.Init(Credential, true, false, Sync, Error, TryWorker))) return false;
        auto Start = [&](const TCHAR* Action, const TCHAR* Args)
        {
            const auto Reply = Call(Endpoint, Action, Args);
            TestEqual(TEXT("Accepted"), Reply.Status, 202);
            return FString(TEXT("/jobs/")) + Reply.Body->GetStringField(TEXT("job"));
        };
        auto Poll = [&](const FString& Job) { return Endpoint.Handle(Request(Verb::VERB_GET, Job)).Body; };
        const FString Render = Start(TEXT("render"), TEXT(R"({"id":"test"})"));
        const FString Build = Start(TEXT("build"), TEXT(R"({"id":"test"})"));
        Endpoint.Tick();
        Endpoint.Tick();
        if (!TestTrue(TEXT("Worker dispatched"), Gate.IsValid() && Active.IsValid())) return false;
        Active->Percent.Store(43);
        const auto Hello = Endpoint.Handle(Request(Verb::VERB_GET, TEXT("/hello")));
        TestTrue(TEXT("Hello is available during work"), Hello.Status == 200 && Hello.Body->GetBoolField(TEXT("busy")));
        TestTrue(TEXT("Fractional progress"), FMath::IsNearlyEqual(Poll(Render)->GetNumberField(TEXT("progress")), .43));
        const auto Cancel = Endpoint.Handle(Request(Verb::VERB_POST, Render + TEXT("/cancel")));
        TestTrue(TEXT("Cancellation accepted"), Cancel.Body->GetBoolField(TEXT("cancelled")));
        TestTrue(TEXT("Worker sees cancellation"), Active->bCancel.Load());
        TestFalse(TEXT("Cancellation prevents committing either pass"), Active->TryBeginCommit());
        Endpoint.Tick();
        TestTrue(TEXT("Cancelling job holds the active slot"), Endpoint.IsBusy() && SyncCalls == 0 && AsyncCalls == 1);
        TestEqual(TEXT("Wait for worker to finish"), Poll(Render)->GetStringField(TEXT("state")), FString(TEXT("running")));
        TestEqual(TEXT("Following work stays queued"), Poll(Build)->GetStringField(TEXT("state")), FString(TEXT("queued")));
        Gate->SetValue(Success(TEXT("render"), MakeShared<FJsonObject>()));
        Endpoint.Tick();
        TestEqual(TEXT("Cancellation wins over a late success"), Poll(Render)->GetStringField(TEXT("state")), FString(TEXT("cancelled")));
        Endpoint.Tick();
        Endpoint.Tick();
        TestTrue(TEXT("Write stays synchronous and runs exactly once"), SyncCalls == 1 && AsyncCalls == 1);
        const FString Immediate = Start(TEXT("verify"), TEXT(R"({"id":"test"})"));
        Endpoint.Tick();
        Endpoint.Tick();
        TestEqual(TEXT("Ready future completed"), Poll(Immediate)->GetStringField(TEXT("state")), FString(TEXT("done")));
        TestTrue(TEXT("Ready future is not replayed"), SyncCalls == 1 && AsyncCalls == 2);
        const FString Fallback = Start(TEXT("render"), TEXT(R"({"id":"test","backend":"metasound"})"));
        Endpoint.Tick();
        Endpoint.Tick();
        TestEqual(TEXT("Fallback completed"), Poll(Fallback)->GetStringField(TEXT("state")), FString(TEXT("done")));
        TestTrue(TEXT("Only an invalid future falls back once"), SyncCalls == 2 && AsyncCalls == 3);
        const FString Writing = Start(TEXT("render"), TEXT(R"({"id":"test"})"));
        Endpoint.Tick();
        Endpoint.Tick();
        TestTrue(TEXT("Worker enters the output stage"), Active->TryBeginCommit());
        const auto TooLate = Endpoint.Handle(Request(Verb::VERB_POST, Writing + TEXT("/cancel")));
        TestFalse(TEXT("Cancellation is refused during an active save"), TooLate.Body->GetBoolField(TEXT("cancelled")));
        TestFalse(TEXT("Late cancellation does not signal the worker"), Active->bCancel.Load());
        TestTrue(TEXT("The commit keeps the queue slot"), Endpoint.IsBusy());
        Gate->SetValue(Success(TEXT("render"), MakeShared<FJsonObject>()));
        Endpoint.Tick();
        TestEqual(TEXT("The save reports its real result"), Poll(Writing)->GetStringField(TEXT("state")), FString(TEXT("done")));
        TestFalse(TEXT("Queue drained"), Endpoint.IsBusy());
        return !HasAnyErrors();
    }

    IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDreamSFXMCPStopTest, "DreamSFX.MCP.WorkerShutdown",
        EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

    bool FDreamSFXMCPStopTest::RunTest(const FString&)
    {
        FProtocol Endpoint;
        FString Error;
        const auto SawCancel = MakeShared<TAtomic<bool>>(false);
        auto Worker = [SawCancel](const FString&, const FObject&, const FProgress& Progress)
        {
            return Async(EAsyncExecution::Thread, [Progress, SawCancel]() -> FObject
            {
                const double Deadline = FPlatformTime::Seconds() + 2.;
                while (!Progress->bCancel.Load() && FPlatformTime::Seconds() < Deadline)
                    FPlatformProcess::Sleep(.001f);
                SawCancel->Store(Progress->bCancel.Load());
                return MakeShared<FJsonObject>();
            });
        };
        if (!TestTrue(TEXT("Init"), Endpoint.Init(Credential, true, false, Success, Error, Worker))) return false;
        Call(Endpoint, TEXT("render"), TEXT(R"({"id":"test"})"));
        Endpoint.Tick();
        Endpoint.Tick();
        Endpoint.Stop();
        TestTrue(TEXT("Module shutdown cancels and joins the worker"), SawCancel->Load());
        TestFalse(TEXT("No active worker after shutdown"), Endpoint.IsBusy());
        return !HasAnyErrors();
    }

}
#endif
