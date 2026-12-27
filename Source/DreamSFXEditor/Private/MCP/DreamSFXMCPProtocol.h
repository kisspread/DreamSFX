#pragma once

#include "CoreMinimal.h"
#include "Async/Future.h"
#include "Dom/JsonObject.h"

struct FHttpServerRequest;
namespace DreamSFX::Agent { struct FRenderProgress; }

namespace DreamSFX::MCP
{
    inline constexpr int32 ProtocolVersion = 1;
    inline constexpr const TCHAR* Route = TEXT("/dream/sfx");
    using FObject = TSharedRef<FJsonObject>;
    using FExecute = TFunction<FObject(const FString&, const FObject&)>;
    using FProgress = TSharedRef<DreamSFX::Agent::FRenderProgress>;
    using FTryAsync = TFunction<TFuture<FObject>(const FString&, const FObject&, const FProgress&)>;

    struct FProtocolReply
    {
        int32 Status;
        FObject Body;

        static FProtocolReply Refuse(int32 Status, const TCHAR* Reason, const FString& Summary);
    };

    /** Game-thread-only protocol state. The only fields shared with a render worker are atomic. */
    class FProtocol
    {
    public:
        ~FProtocol();
        bool Init(FString InToken, bool bInHost, bool bInRender, FExecute InExecute, FString& Error, FTryAsync InAsync = {});
        FObject Discovery(int32 Port) const;
        FProtocolReply Handle(const FHttpServerRequest& Request);
        void Tick();
        bool IsBusy() const;
        bool IsClosing() const { return bClosing; }
        /** Cancel pending work and join the worker before the editor module unloads. */
        void Stop();
    private:
        struct FJob
        {
            FString Id;
            FString Action;
            TSharedPtr<FJsonObject> Args;
            TSharedPtr<FJsonObject> Result;
            TSharedPtr<DreamSFX::Agent::FRenderProgress> Progress;
            TFuture<FObject> Render;
            FString State = TEXT("queued");
            double FinishedAt = 0.;
        };

        FObject Identity() const;
        FProtocolReply Call(const TArray<uint8>& Body);
        FProtocolReply JobRequest(const FString& Id, bool bCancel);
        bool Cancel(FJob& Job);
        void RequestClose();
        void PollRender(FJob& Job);
        void Complete(FJob& Job, FObject Result);
        void Finish(FJob& Job, FObject Result, const TCHAR* State);
        void Prune();

        FString Token;
        FString Version;
        bool bHost = false;
        bool bRender = false;
        bool bClosing = false;
        bool bExecuting = false;
        FExecute Execute;
        FTryAsync TryAsync;
        TMap<FString,bool> Actions;
        TArray<TSharedRef<FJob>> Jobs;
    };
}
