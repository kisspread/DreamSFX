#include "Agent/DreamSFXAssetTarget.h"
#include "DreamSFXCue.h"
#include "DreamSFXGraphAsset.h"
#include "MetasoundSource.h"
#include "Misc/FileHelper.h"
#include "Serialization/JsonSerializer.h"
#include "Sound/SoundBase.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UnrealType.h"

namespace DreamSFX::Agent
{
    namespace Composition
    {
        // The file is data. No UObject class names, arbitrary package destinations
        // or reflected object deserialization are accepted.
        struct FReader
        {
            FString Error;
            TArray<TStrongObjectPtr<USoundBase>> KeepAlive;
            int32 TotalReferences = 0;

            bool Fail(const FString& Message)
            {
                if (Error.IsEmpty()) Error = Message;
                return false;
            }

            bool CheckKeys(const FObject& Item, std::initializer_list<const TCHAR*> Allowed)
            {
                for (const auto& Pair : Item->Values)
                {
                    const FString Key(*Pair.Key);
                    bool bFound = false;
                    for (const auto* Name : Allowed) if (Key.Equals(Name, ESearchCase::CaseSensitive)) { bFound = true; break; }
                    if (!bFound) return Fail(TEXT("Unknown field '") + Key + TEXT("'."));
                }
                return true;
            }

            bool Label(const FObject& Item, const TCHAR* Key, FName& Name, bool bRequired = false)
            {
                if (!bRequired && !Item->HasField(Key)) return true;
                const FString LabelText = String(Item, Key);
                if (LabelText.IsEmpty() || LabelText.Len() > 96 || LabelText.TrimStartAndEnd() != LabelText ||
                    !Item->HasTypedField<EJson::String>(Key) || LabelText.Equals(TEXT("None"), ESearchCase::IgnoreCase))
                    return Fail(FString(TEXT("Expected a name for ")) + Key);
                Name = FName(*LabelText);
                return true;
            }

            bool Scalar(const FObject& Item, const TCHAR* Key, float& Value)
            {
                if (!Item->HasField(Key)) return true;
                if (!Item->HasTypedField<EJson::Number>(Key) || !Item->TryGetNumberField(Key, Value) || !FMath::IsFinite(Value))
                    return Fail(FString(TEXT("Expected a finite numeric value for ")) + Key);
                return true;
            }

            bool ReadValues(const FObject& Item, const TCHAR* Key, int32 Limit, TArray<FDreamSFXValue>& Values)
            {
                if (!Item->HasField(Key)) return true;
                const TSharedPtr<FJsonObject>* Object = nullptr;
                if (!Item->TryGetObjectField(Key, Object) || (*Object)->Values.Num() > Limit)
                    return Fail(FString::Printf(TEXT("Expected at most %d named values in %s."), Limit, Key));
                for (const auto& Pair : (*Object)->Values)
                {
                    const FString Name(*Pair.Key);
                    float V = 0.f;
                    if (Name.IsEmpty() || Name.Len() > 96 || Pair.Value->Type != EJson::Number ||
                        !Pair.Value->TryGetNumber(V) || !FMath::IsFinite(V))
                        return Fail(FString(TEXT("Invalid name or value in ")) + Key);
                    Values.Add({FName(*Name), V});
                }
                Values.Sort([](const auto& A, const auto& B){ return A.Name.LexicalLess(B.Name); });
                return true;
            }

            bool MapValue(const FObject& Obj, FDreamSFXCueMapping& Mapping)
            {
                if (!CheckKeys(Obj, {TEXT("macro"), TEXT("target"), TEXT("input"), TEXT("min"), TEXT("max")})) return false;
                const FString Target = String(Obj, TEXT("target"));
                if (Target == TEXT("gain")) Mapping.Target = EDreamSFXCueTarget::Gain;
                else if (Target == TEXT("pitch")) Mapping.Target = EDreamSFXCueTarget::Pitch;
                else if (Target == TEXT("input")) Mapping.Target = EDreamSFXCueTarget::Input;
                else return Fail(TEXT("The mapping target must be input, gain or pitch."));
                if ((Mapping.Target == EDreamSFXCueTarget::Input) != Obj->HasField(TEXT("input")))
                    return Fail(TEXT("Only an input mapping requires an input name."));
                return Label(Obj, TEXT("macro"), Mapping.Macro, true) && Label(Obj, TEXT("input"), Mapping.Input) &&
                    Scalar(Obj, TEXT("min"), Mapping.Min) && Scalar(Obj, TEXT("max"), Mapping.Max);
            }

            bool ReadLayer(const FObject& Obj, FDreamSFXCueLayer& Layer)
            {
                if (!CheckKeys(Obj, {TEXT("name"), TEXT("mode"), TEXT("medium"), TEXT("trigger"), TEXT("state"), TEXT("spatial"),
                                     TEXT("priority"), TEXT("gain"), TEXT("pitch"), TEXT("fadeInSeconds"), TEXT("variants"),
                                     TEXT("values"), TEXT("mappings")})) return false;
                if (!Label(Obj, TEXT("name"), Layer.Name, true) || !Label(Obj, TEXT("medium"), Layer.Medium) ||
                    !Label(Obj, TEXT("trigger"), Layer.Trigger) || !Label(Obj, TEXT("state"), Layer.State) ||
                    !Scalar(Obj, TEXT("gain"), Layer.Gain) || !Scalar(Obj, TEXT("pitch"), Layer.Pitch) ||
                    !Scalar(Obj, TEXT("fadeInSeconds"), Layer.FadeInSeconds)) return false;
                const FString Mode = String(Obj, TEXT("mode"));
                if (Mode == TEXT("oneshot")) Layer.Mode = EDreamSFXPlaybackMode::OneShot;
                else if (Mode == TEXT("loop")) Layer.Mode = EDreamSFXPlaybackMode::Loop;
                else if (Mode == TEXT("live")) Layer.Mode = EDreamSFXPlaybackMode::Live;
                else return Fail(TEXT("Mode must be oneshot, loop or live."));
                if (Obj->HasField(TEXT("spatial")) && !Obj->HasTypedField<EJson::String>(TEXT("spatial"))) return Fail(TEXT("Invalid spatial mode."));
                const FString Spatial = String(Obj, TEXT("spatial"), TEXT("stereo"));
                if (Spatial == TEXT("world")) Layer.Spatial = EDreamSFXSpatialMode::World;
                else if (Spatial != TEXT("stereo")) return Fail(TEXT("Spatial mode must be stereo or world."));
                if (Obj->HasField(TEXT("priority")) && (!Obj->HasTypedField<EJson::Number>(TEXT("priority")) ||
                    !Obj->TryGetNumberField(TEXT("priority"), Layer.Priority) || double(Layer.Priority) != Obj->GetNumberField(TEXT("priority"))))
                    return Fail(TEXT("Priority must be an integer."));

                const FArray* Variants = nullptr;
                if (!Obj->TryGetArrayField(TEXT("variants"), Variants) || Variants->IsEmpty() || Variants->Num() > 16 ||
                    (TotalReferences += Variants->Num()) > 128) return Fail(TEXT("Provide 1 to 16 variants and at most 128 total references."));
                for (const auto& PathValue : *Variants)
                {
                    FString Path;
                    if (!PathValue->TryGetString(Path) || !Path.StartsWith(TEXT("/Game/")) || Path.Len() > 512 ||
                        Path.Contains(TEXT(":")) || !FPackageName::IsValidObjectPath(Path) ||
                        !FPackageName::DoesPackageExist(FPackageName::ObjectPathToPackageName(Path)))
                        return Fail(TEXT("Variants must be saved /Game/.../Name.Name sound assets."));
                    auto* Asset = LoadObject<USoundBase>(nullptr, *Path, nullptr, LOAD_NoWarn | LOAD_Quiet);
                    if (!Asset || !Asset->GetPathName().Equals(Path, ESearchCase::IgnoreCase) || Asset->GetPackage()->IsDirty())
                        return Fail(TEXT("Missing, redirected or unsaved sound: ") + Path);
                    KeepAlive.Emplace(Asset);
                    Layer.Variants.Emplace(Asset);
                    if (auto* Source = Cast<UMetaSoundSource>(Asset); Source && !Source->IsRegistered()) Source->InitResources();
                }
                if (!ReadValues(Obj, TEXT("values"), 8, Layer.Values)) return false;
                if (Obj->HasField(TEXT("mappings")))
                {
                    const FArray* Mappings = nullptr;
                    if (!Obj->TryGetArrayField(TEXT("mappings"), Mappings) || Mappings->Num() > 10)
                        return Fail(TEXT("Expected up to ten mappings."));
                    for (const auto& Item : *Mappings)
                    {
                        if (Item->Type != EJson::Object || !MapValue(Item->AsObject().ToSharedRef(), Layer.Mappings.AddDefaulted_GetRef()))
                            return Fail(TEXT("Invalid mapping object."));
                    }
                }
                return true;
            }

            bool Read(const FObject& Json, UDreamSFXCue& Cue)
            {
                if (!CheckKeys(Json, {TEXT("id"), TEXT("macros"), TEXT("layers")}) ||
                    !ReadValues(Json, TEXT("macros"), 16, Cue.Macros)) return false;
                const FArray* Layers = nullptr;
                if (!Json->TryGetArrayField(TEXT("layers"), Layers) || Layers->IsEmpty() || Layers->Num() > 32)
                    return Fail(TEXT("Expected an array of 1 to 32 layers."));
                for (const auto& Item : *Layers)
                {
                    if (Item->Type != EJson::Object || !ReadLayer(Item->AsObject().ToSharedRef(), Cue.Layers.AddDefaulted_GetRef()))
                    {
                        Error = FString::Printf(TEXT("layers[%d]: %s"), Cue.Layers.Num() - 1, Error.IsEmpty() ? TEXT("Expected a layer object") : *Error);
                        return false;
                    }
                }
                return Cue.Validate(Error);
            }
        };
    }

    void Compose(const FObject& Args, FAgentReply& Out)
    {
        const FString File = String(Args, TEXT("file"));
        FString Full, Text;
        TSharedPtr<FJsonObject> Source;
        if (!ProjectInputPath(File, TEXT("DSFX/Cues"), TEXT(".json"), Full) ||
            IFileManager::Get().FileSize(*Full) > (1 << 20) || !FFileHelper::LoadFileToString(Text, *Full) ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Source) || !Source ||
            !Source->HasTypedField<EJson::String>(TEXT("id")) || !SafeName(Source->GetStringField(TEXT("id"))))
        {
            Out.Fail(TEXT("DSFX340"), TEXT("Expected DSFX/Cues/...json up to 1 MiB with a valid lower-case id."), TEXT("source-error"));
            return;
        }
        const FString Id = Source->GetStringField(TEXT("id"));
        const FString Name = TEXT("DA_") + FPackageName::GetLongPackageAssetName(V2::GraphPackageName(FName(*Id))).RightChop(3);
        const FString Package = TEXT("/Game/DreamSFX/Cues/") + Name;
        TStrongObjectPtr<UDreamSFXCue> Draft(NewObject<UDreamSFXCue>(GetTransientPackage()));
        Composition::FReader Reader;
        if (!Reader.Read(Source.ToSharedRef(), *Draft))
        {
            Out.Issue(TEXT("DSFX341"), Reader.Error, File);
            Out.Fail(TEXT("DSFX341"), Reader.Error, TEXT("source-error"));
            return;
        }
        Out.Data->SetStringField(TEXT("id"), Id);
        Out.Data->SetStringField(TEXT("cuePath"), Package + TEXT(".") + Name);
        Out.Data->SetStringField(TEXT("file"), File);
        Out.Data->SetNumberField(TEXT("layers"), Draft->Layers.Num());
        Out.Data->SetNumberField(TEXT("macros"), Draft->Macros.Num());
        Out.Data->SetNumberField(TEXT("references"), Reader.TotalReferences);
        if (!Args->HasField(TEXT("validateOnly")) || Flag(Args, TEXT("validateOnly")))
        {
            Out.Data->SetStringField(TEXT("status"), TEXT("validated"));
            Out.Summary = TEXT("Validated all cue layers and resident sound controls. No assets written.");
            return;
        }
        FString Current;
        if (!FFileHelper::LoadFileToString(Current, *Full) || Current != Text)
        {
            Out.Fail(TEXT("DSFX303"), TEXT("Cue JSON changed since validation. Retry with the latest file."));
            return;
        }
        FGeneratedTarget Target;
        if (!Target.Prepare(Package, Out)) return;
        if (Target.Existing)
        {
            auto* Cue = Cast<UDreamSFXCue>(Target.Existing);
            const auto* LayerProp = FindFProperty<FArrayProperty>(UDreamSFXCue::StaticClass(), GET_MEMBER_NAME_CHECKED(UDreamSFXCue, Layers));
            const auto* MacroProp = FindFProperty<FArrayProperty>(UDreamSFXCue::StaticClass(), GET_MEMBER_NAME_CHECKED(UDreamSFXCue, Macros));
            if (!Cue || Cue->SourceFile != File || !LayerProp || !MacroProp || !LayerProp->Identical_InContainer(Cue, Draft.Get()) ||
                !MacroProp->Identical_InContainer(Cue, Draft.Get()))
            {
                Out.Fail(TEXT("DSFX342"), TEXT("An existing cue differs. Give the new composition another ID or reconcile the edited asset."));
                return;
            }
            Out.Data->SetStringField(TEXT("status"), TEXT("unchanged"));
            Out.Summary = TEXT("Cue unchanged.");
            return;
        }
        auto* Cue = NewObject<UDreamSFXCue>(Target.Package, Target.Name, RF_Public | RF_Standalone);
        Cue->SourceFile = File;
        Cue->Layers = MoveTemp(Draft->Layers);
        Cue->Macros = MoveTemp(Draft->Macros);
        if (!Target.Save(Cue, Out)) return;
        Out.Data->SetStringField(TEXT("status"), TEXT("created"));
        Out.Summary = TEXT("Created a DreamSFX cue. Assign the asset to Start DreamSFX Cue on a cue component.");
    }
}
