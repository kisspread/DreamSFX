#include "DreamSFXVerificationPrivate.h"

#include "DreamSFXGraphInstance.h"

#include <initializer_list>

namespace DreamSFX::Agent::Verification
{
    namespace Scenario
    {
        using FValue = TSharedPtr<FJsonValue>;

        static bool Invalid(FString& Error, FString Detail)
        {
            Error = MoveTemp(Detail);
            return false;
        }

        static bool Fields(const FJsonObject& Object, std::initializer_list<const TCHAR*> Allowed, FString& Error)
        {
            for (const auto& Pair : Object.Values)
            {
                const FString Key(Pair.Key.Len(), *Pair.Key);
                bool bFound = false;
                for (const TCHAR* Name : Allowed)
                    if (Key.Equals(Name, ESearchCase::CaseSensitive)) { bFound = true; break; }
                if (!bFound) return Invalid(Error, TEXT("Unknown field ") + Key.Left(80));
            }
            return true;
        }

        // TryGetNumber also accepts numeric strings. A replay must use JSON numbers.
        static bool Number(const FValue& Value, double Min, double Max, double& Out)
        {
            return Value && Value->Type == EJson::Number && Value->TryGetNumber(Out)
                && FMath::IsFinite(Out) && Out >= Min && Out <= Max;
        }

        static bool ReadInputs(const V2::FGraphIR& Graph, const FValue& Values, FStep& Step, FString& Error)
        {
            if (!Values || Values->Type != EJson::Object || !Values->AsObject() || Values->AsObject()->Values.Num() > 8)
                return Invalid(Error, TEXT("Expected an object with up to eight named inputs"));
            for (const auto& Pair : Values->AsObject()->Values)
            {
                const FString Key(Pair.Key.Len(), *Pair.Key);
                const int32 Id = Graph.Inputs.IndexOfByPredicate(
                    [&](const auto& In) { return Key.Equals(In.Name.ToString(), ESearchCase::IgnoreCase); });
                if (Id == INDEX_NONE || Step.Values.Contains(Id))
                    return Invalid(Error, TEXT("Unknown or duplicate input ") + Key.Left(80));
                const auto& Input = Graph.Inputs[Id];
                double V;
                if (!Number(Pair.Value, Input.Minimum, Input.Maximum, V) || FMath::Abs(V) > MAX_flt || float(V) == V2::UnsetProgramControl)
                    return Invalid(Error, FString::Printf(TEXT("Input %s requires a finite float in [%.12g, %.12g]"),
                        *Key, Input.Minimum, Input.Maximum));
                // Negative zero can be the transport's "automatic" sentinel.
                Step.Values.Add(Id, V == 0. ? 0.f : float(V));
            }
            return true;
        }

        static bool ReadState(const V2::FGraphIR& Graph, const FValue& Value, FName& State, FString& Error)
        {
            if (Value && Value->Type == EJson::String)
            {
                const FString Text = Value->AsString();
                const FName* Found = Graph.StateNames.FindByPredicate(
                    [&](FName Name) { return Text.Equals(Name.ToString(), ESearchCase::IgnoreCase); });
                if (Found) { State = *Found; return true; }
                return Invalid(Error, TEXT("Unknown state ") + Text.Left(80));
            }
            return Invalid(Error, TEXT("Expected a state name"));
        }

        static bool ReadChange(const V2::FGraphIR& Graph, const FJsonObject& Object, FScenario& Plan, FString& Error)
        {
            if (!Fields(Object, { TEXT("ms"), TEXT("values"), TEXT("state"), TEXT("clear"), TEXT("stop") }, Error))
                return false;
            double Ms;
            if (!Number(Object.TryGetField(TEXT("ms")), 0., MaxDurationMs, Ms))
                return Invalid(Error, TEXT("Expected ms within the render interval"));
            if (!Plan.Changes.IsEmpty() && Ms <= Plan.Changes.Last().Ms)
                return Invalid(Error, TEXT("Use strictly increasing ms, batching simultaneous updates together"));

            FStep& Step = Plan.Changes.AddDefaulted_GetRef();
            Step.Ms = Ms;
            // Never deliver a command earlier than its requested sample.
            Step.Frame = FMath::CeilToInt(Ms * Plan.Rate / 1000.);
            if (Step.Frame >= Plan.FrameLimit)
                return Invalid(Error, TEXT("Change starts outside the render interval"));
            if (const auto Stop = Object.TryGetField(TEXT("stop")))
            {
                if (Stop->Type != EJson::Boolean || !Stop->AsBool() || Object.Values.Num() != 2 || Step.Frame == 0)
                    return Invalid(Error, TEXT("A stop must be {ms: positive timestamp, stop: true}"));
                Step.bStop = true;
                return true;
            }
            if (const auto State = Object.TryGetField(TEXT("state")))
            {
                if (!Plan.bLive || Ms == 0.) return Invalid(Error, TEXT("Use initialState for time zero and state only in live mode"));
                if (!ReadState(Graph, State, Step.State, Error)) return false;
            }
            if (const auto Values = Object.TryGetField(TEXT("values")); Values && !ReadInputs(Graph, Values, Step, Error))
                return false;
            if (const auto Clear = Object.TryGetField(TEXT("clear")))
            {
                if (Clear->Type != EJson::Array || Clear->AsArray().Num() > 8)
                    return Invalid(Error, TEXT("Expected up to eight names in clear"));
                for (const auto& Value : Clear->AsArray())
                {
                    if (!Value || Value->Type != EJson::String) return Invalid(Error, TEXT("Expected input name in clear"));
                    const FString Key = Value->AsString();
                    const int32 Id = Graph.Inputs.IndexOfByPredicate(
                        [&](const auto& In) { return Key.Equals(In.Name.ToString(), ESearchCase::IgnoreCase); });
                    if (Id == INDEX_NONE || Step.Values.Contains(Id))
                        return Invalid(Error, TEXT("Unknown or duplicate input in clear: ") + Key.Left(80));
                    Step.Values.Add(Id, TOptional<float>());
                }
            }
            if (Step.State.IsNone() && Step.Values.IsEmpty())
                return Invalid(Error, TEXT("Empty change, specify values, clear, state or stop"));
            return true;
        }

        static bool ReadExpect(const FValue& Value, const FScenario& Plan, FWindow& Check, FString& Error)
        {
            if (!Value || Value->Type != EJson::Object || !Value->AsObject())
                return Invalid(Error, TEXT("Expected a window object"));
            const FJsonObject& Object = *Value->AsObject();
            if (!Fields(Object, {
                    TEXT("ms"), TEXT("silent"), TEXT("minPeakDbfs"), TEXT("maxPeakDbfs"), TEXT("minRmsDbfs"), TEXT("maxRmsDbfs"),
                    TEXT("leftOverRightDbMin"), TEXT("rightOverLeftDbMin"), TEXT("maxAbsDc"), TEXT("minCorrelation"), TEXT("maxCorrelation")
                }, Error)) return false;
            const auto Times = Object.TryGetField(TEXT("ms"));
            double Begin, End;
            if (!Times || Times->Type != EJson::Array || Times->AsArray().Num() != 2
                || !Number(Times->AsArray()[0], 0., MaxDurationMs, Begin)
                || !Number(Times->AsArray()[1], 0., MaxDurationMs, End))
                return Invalid(Error, TEXT("Expected ms: [start, end]"));
            Check.Begin = FMath::RoundToInt(Begin * Plan.Rate / 1000.);
            Check.End = FMath::RoundToInt(End * Plan.Rate / 1000.);
            if (Check.Begin >= Check.End || Check.End > Plan.FrameLimit)
                return Invalid(Error, TEXT("Expected a non-empty interval within the requested audio duration"));
            if (Object.Values.Num() < 2) return Invalid(Error, TEXT("Expected at least one assertion"));
            if (Object.HasField(TEXT("silent")) && !Object.HasTypedField<EJson::Boolean>(TEXT("silent")))
                return Invalid(Error, TEXT("silent must be boolean"));
            struct FLimit { const TCHAR* Key; double Min, Max; };
            const FLimit Limits[] = {
                {TEXT("minRmsDbfs"), FloorDb, 0.}, {TEXT("maxRmsDbfs"), FloorDb, 0.},
                {TEXT("minPeakDbfs"), FloorDb, 0.}, {TEXT("maxPeakDbfs"), FloorDb, 0.},
                {TEXT("leftOverRightDbMin"), 0., -FloorDb}, {TEXT("rightOverLeftDbMin"), 0., -FloorDb},
                {TEXT("maxAbsDc"), 0., 1.}, {TEXT("minCorrelation"), -1., 1.}, {TEXT("maxCorrelation"), -1., 1.}
            };
            for (const auto& L : Limits)
            {
                double V;
                if (const auto Field = Object.TryGetField(L.Key); Field && !Number(Field, L.Min, L.Max, V))
                    return Invalid(Error, FString::Printf(TEXT("%s must be in [%g, %g]"), L.Key, L.Min, L.Max));
            }
            for (const TCHAR* Quantity : { TEXT("RmsDbfs"), TEXT("PeakDbfs"), TEXT("Correlation") })
            {
                const FString Min = FString(TEXT("min")) + Quantity;
                const FString Max = FString(TEXT("max")) + Quantity;
                if (Object.HasField(Min) && Object.HasField(Max) && Object.GetNumberField(Min) > Object.GetNumberField(Max))
                    return Invalid(Error, Min + TEXT(" exceeds ") + Max);
            }
            if (Object.HasField(TEXT("leftOverRightDbMin")) && Object.HasField(TEXT("rightOverLeftDbMin")))
                return Invalid(Error, TEXT("Specify only one stereo direction"));
            Check.Expected = Value->AsObject().ToSharedRef();
            return true;
        }

        static bool ReadAnalysis(const FJsonObject& Request, FScenario& Plan, FString& Error)
        {
            if (const auto Window = Request.TryGetField(TEXT("windowMs")))
            {
                double Ms;
                if (!Number(Window, 10., MaxDurationMs, Ms))
                    return Invalid(Error, TEXT("windowMs must be in [10, 150000]"));
                Plan.WindowFrames = FMath::RoundToInt(Ms * Plan.Rate / 1000.);
                if (FMath::DivideAndRoundUp(Plan.FrameLimit, Plan.WindowFrames) > MaxWindows)
                    return Invalid(Error, TEXT("Increase windowMs to produce at most 512 windows"));
            }
            if (const auto List = Request.TryGetField(TEXT("expect")))
            {
                if (List->Type != EJson::Array || List->AsArray().IsEmpty() || List->AsArray().Num() > MaxExpect)
                    return Invalid(Error, TEXT("expect must contain 1-128 assertion windows"));
                int64 Total = 0;
                for (const auto& Item : List->AsArray())
                {
                    auto& Check = Plan.Checks.AddDefaulted_GetRef();
                    if (!ReadExpect(Item, Plan, Check, Error))
                        return Invalid(Error, FString::Printf(TEXT("expect[%d]: %s"), Plan.Checks.Num() - 1, *Error));
                    Total += Check.End - Check.Begin;
                    if (Total > 8LL * Plan.FrameLimit)
                        return Invalid(Error, TEXT("Combined assertion windows exceed eight passes over the render"));
                }
            }
            return true;
        }
    }

    bool ParseAnalysis(const FJsonObject& Request, FScenario& Plan, FString& Error)
    {
        return Scenario::Fields(Request, {TEXT("windowMs"), TEXT("expect")}, Error)
            && Scenario::ReadAnalysis(Request, Plan, Error);
    }

    bool Parse(const V2::FGraphPtr& Graph, const FJsonObject& Request, FScenario& Plan, FString& Error)
    {
        using namespace Scenario;
        if (!Graph || !Graph->Program) return Invalid(Error, TEXT("Expected a compiled DreamSFX program"));
        if (!Fields(Request, {
                TEXT("backend"), TEXT("mode"), TEXT("sampleRate"), TEXT("durationMs"), TEXT("initialState"),
                TEXT("inputs"), TEXT("changes"), TEXT("compareInputs"), TEXT("windowMs"), TEXT("expect"), TEXT("expectStarts")
            }, Error)) return false;
        if (const auto Backend = Request.TryGetField(TEXT("backend")))
        {
            if (Backend->Type != EJson::String) return Invalid(Error, TEXT("backend must be a string"));
            Plan.Backend = Backend->AsString();
            if (Plan.Backend != TEXT("core") && Plan.Backend != TEXT("metasound") && Plan.Backend != TEXT("both"))
                return Invalid(Error, TEXT("Expected backend core, metasound or both"));
        }
        if (const auto Mode = Request.TryGetField(TEXT("mode")))
        {
            if (Mode->Type != EJson::String || (Mode->AsString() != TEXT("oneshot") && Mode->AsString() != TEXT("live")))
                return Invalid(Error, TEXT("Expected mode oneshot or live"));
            Plan.bLive = Mode->AsString() == TEXT("live");
        }
        if (const auto Rate = Request.TryGetField(TEXT("sampleRate")))
        {
            double Hz;
            if (!Number(Rate, MinRate, MaxRate, Hz) || Hz != FMath::FloorToDouble(Hz))
                return Invalid(Error, TEXT("sampleRate must be an integer from 8000 to 96000"));
            Plan.Rate = int32(Hz);
        }
        if (const auto Duration = Request.TryGetField(TEXT("durationMs")))
        {
            double Ms;
            if (!Number(Duration, 0., MaxDurationMs, Ms) || (Plan.FrameLimit = FMath::RoundToInt(Ms * Plan.Rate / 1000.)) < 1)
                return Invalid(Error, TEXT("durationMs must cover at least one sample frame and be at most 150000 ms"));
            Plan.bExplicitDuration = true;
        }
        else
        {
            if (Plan.bLive) return Invalid(Error, TEXT("Live rendering needs an explicit durationMs"));
            if (!FMath::IsWithinInclusive(Graph->DurationSeconds, 0., 120.) ||
                !FMath::IsWithinInclusive(Graph->VoiceTailSeconds, 0., 30.))
                return Invalid(Error, TEXT("Invalid compiled duration or release tail"));
            Plan.FrameLimit = FMath::RoundToInt(Graph->DurationSeconds * Plan.Rate)
                + FMath::RoundToInt(Graph->VoiceTailSeconds * Plan.Rate);
            if (Plan.FrameLimit < 1) return Invalid(Error, TEXT("The compiled sound has no samples at this rate"));
        }
        if (Plan.bLive)
        {
            if (!Request.HasField(TEXT("initialState"))) return Invalid(Error, TEXT("Live rendering needs an explicit initialState"));
            if (!ReadState(*Graph, Request.TryGetField(TEXT("initialState")), Plan.Initial.State, Error)) return false;
        }
        else if (Request.HasField(TEXT("initialState")))
            return Invalid(Error, TEXT("initialState takes over the graph, use mode live and supply durationMs"));
        if (const auto Inputs = Request.TryGetField(TEXT("inputs")); Inputs && !ReadInputs(*Graph, Inputs, Plan.Initial, Error))
            return false;
        if (const auto Changes = Request.TryGetField(TEXT("changes")))
        {
            if (Changes->Type != EJson::Array || Changes->AsArray().Num() > MaxChanges)
                return Invalid(Error, TEXT("changes must be an array of up to 4096 updates"));
            const FArray& Steps = Changes->AsArray();
            for (int32 I = 0; I < Steps.Num(); ++I)
            {
                const auto& Step = Steps[I];
                if (!Step || Step->Type != EJson::Object || !Step->AsObject())
                    return Invalid(Error, FString::Printf(TEXT("changes[%d] must be an object"), I));
                if (!ReadChange(*Graph, *Step->AsObject(), Plan, Error))
                    return Invalid(Error, FString::Printf(TEXT("changes[%d]: %s"), I, *Error));
                if (Plan.Changes.Last().bStop && I + 1 != Steps.Num())
                    return Invalid(Error, TEXT("stop must be the last change"));
            }
            if (!Plan.Changes.IsEmpty() && Plan.Changes[0].Frame == 0)
            {
                for (const auto& Pair : Plan.Changes[0].Values)
                {
                    if (Plan.Initial.Values.Contains(Pair.Key))
                        return Invalid(Error, TEXT("Duplicate input in inputs and changes[0] at time zero"));
                    Plan.Initial.Values.Add(Pair.Key, Pair.Value);
                }
                Plan.Changes.RemoveAt(0);
            }
        }
        if (const auto Compare = Request.TryGetField(TEXT("compareInputs")))
        {
            if (!ReadInputs(*Graph, Compare, Plan.Compare, Error)) return false;
            if (Plan.Compare.Values.IsEmpty()) return Invalid(Error, TEXT("compareInputs needs at least one value"));
        }
        if (const auto Banks = Request.TryGetField(TEXT("expectStarts")))
        {
            if (Banks->Type != EJson::Object || !Banks->AsObject() || Banks->AsObject()->Values.IsEmpty() || Banks->AsObject()->Values.Num() > 64)
                return Invalid(Error, TEXT("expectStarts must map 1-64 voice bank names to cumulative counts"));
            const TArray<FName> Names = V2::FGraphInstance::GetVoiceBankNames(Graph);
            for (const auto& Pair : Banks->AsObject()->Values)
            {
                const FString Key(Pair.Key.Len(), *Pair.Key);
                const FName* Name = Names.FindByPredicate(
                    [&](FName Bank) { return Key.Equals(Bank.ToString(), ESearchCase::IgnoreCase); });
                double Expected;
                if (!Name || Plan.ExpectedStarts.Contains(*Name))
                    return Invalid(Error, TEXT("Unknown or duplicate voice bank ") + Key.Left(80));
                if (!Number(Pair.Value, 0., MAX_int32, Expected) || Expected != FMath::FloorToDouble(Expected))
                    return Invalid(Error, TEXT("expectStarts requires nonnegative integers"));
                Plan.ExpectedStarts.Add(*Name, int32(Expected));
            }
        }
        return ReadAnalysis(Request, Plan, Error);
    }
}
