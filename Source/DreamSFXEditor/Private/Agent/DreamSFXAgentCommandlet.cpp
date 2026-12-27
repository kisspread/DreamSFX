#include "Agent/DreamSFXAgentCommandlet.h"
#include "Agent/DreamSFXAgentInternal.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Serialization/JsonSerializer.h"

int32 UDreamSFXAgentCommandlet::Main(const FString& Params)
{
    using namespace DreamSFX::Agent;
    FString RequestFile, ReportFile;
    if (!FParse::Value(*Params, TEXT("Request="), RequestFile) ||
        !FParse::Value(*Params, TEXT("Report="), ReportFile) ||
        !ReportFile.EndsWith(TEXT(".json")) || FPaths::IsSamePath(RequestFile, ReportFile))
    {
        UE_LOG(LogTemp, Error, TEXT("Expected -Request=<input.json> -Report=<different-output.json>."));
        return 2;
    }
    FString Body;
    TSharedPtr<FJsonObject> Request;
    FAgentReply Failure;
    const int64 Size = IFileManager::Get().FileSize(*RequestFile);
    if (Size <= 0 || Size > (4 << 20) || !FFileHelper::LoadFileToString(Body, *RequestFile) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Body), Request) || !Request)
    {
        Failure.Fail(TEXT("DSFX300"), TEXT("Expected a JSON request object of at most 4 MiB."));
    }

    auto Run = [](const FObject& Item) -> FObject
    {
        const TSharedPtr<FJsonObject>* Args = nullptr;
        if (Item->HasField(TEXT("args")) && !Item->TryGetObjectField(TEXT("args"), Args))
        {
            FAgentReply Invalid;
            Invalid.Fail(TEXT("DSFX300"), TEXT("args must be an object."));
            return Invalid.ToJson();
        }
        const FString Action = String(Item, TEXT("action"));
        const FObject Result = Execute(Action, Args ? Args->ToSharedRef() : MakeShared<FJsonObject>());
        UE_LOG(LogTemp, Display, TEXT("DSFX_AGENT %s %s %s"), *Action, *String(Result, TEXT("outcome")), *String(Result, TEXT("summary")));
        return Result;
    };

    FObject Report = MakeShared<FJsonObject>();
    if (!Failure.bOk) Report = Failure.ToJson();
    else if (Request->HasField(TEXT("requests")))
    {
        const FArray* Requests = nullptr;
        if (!Request->TryGetArrayField(TEXT("requests"), Requests) || Requests->IsEmpty() || Requests->Num() > 128)
        {
            Failure.Fail(TEXT("DSFX300"), TEXT("Expected between 1 and 128 requests."));
            Report = Failure.ToJson();
        }
        else
        {
            FArray Results;
            bool bSuccess = true;
            for (const auto& Value : *Requests)
            {
                const TSharedPtr<FJsonObject>* Object = nullptr;
                if (!Value->TryGetObject(Object))
                {
                    Failure.Fail(TEXT("DSFX300"), TEXT("Expected an action object in requests."));
                    Add(Results, Failure.ToJson());
                    bSuccess = false;
                    break;
                }
                const FObject Response = Run(Object->ToSharedRef());
                Add(Results, Response);
                bSuccess &= Flag(Response, TEXT("ok"));
                if (!bSuccess && !Flag(Request.ToSharedRef(), TEXT("continueOnError"))) break;
            }
            Report->SetBoolField(TEXT("ok"), bSuccess);
            Report->SetArrayField(TEXT("results"), Results);
            Report->SetNumberField(TEXT("requested"), Requests->Num());
        }
    }
    else Report = Run(Request.ToSharedRef());

    if (!SaveJson(Report, FPaths::ConvertRelativePathToFull(ReportFile)))
    {
        UE_LOG(LogTemp, Error, TEXT("Cannot save the DreamSFX Agent report."));
        return 2;
    }
    return Flag(Report, TEXT("ok")) ? 0 : 1;
}
