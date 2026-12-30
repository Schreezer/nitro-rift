#pragma once
#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "ApexNetTiming.h"

class UApexGameInstance;
class IWebSocket;
class FJsonObject;

// One session per local game instance. No network traffic before opting in.
class FApexOnline : public TSharedFromThis<FApexOnline>
{
public:
	void Init(UApexGameInstance* Instance);
	void Shutdown();
	void Quick();
	void Create();
	void Join(const FString& Digits);
	void Leave();
	void Ready();
	void Sample(const FTransform& Pose, float Fraction, bool bFinished);
	bool GetOpponent(FTransform& Pose, float& Fraction) const;
	bool IsOnlineRace() const { return bInRace; }
	bool IsComplete() const { return Phase == TEXT("results"); }
	bool IsFailed() const { return !Failure.IsEmpty(); }
	bool IsBusy() const { return !Phase.IsEmpty() && !IsComplete() && !IsFailed(); }
	bool IsPrivate() const { return bPrivate; }
	bool OpponentConnected() const;
	int32 InvalidSeat() const { return Invalid; }
	static bool StagingQA();
	FString Code() const { return Room; }
	FString Status() const;
	int32 Slot() const { return Seat; }
	int32 Winner() const { return WinnerSeat; }
	int32 PingMs() const { return RTT; }
	double TimeFor(int32 Index) const { return Index >= 0 && Index < 2 ? Times[Index] : 0.; }
	float OpponentProgress() const { return RivalFraction; }
	double SecondsToStart() const;
private:
	void Open(const FString& Path);
	void Drop();
	void Lost();
	void Fail(const FString& Reason);
	void Send(const FString& Text);
	void Message(const FString& Text);
	void Ping();
	void Background();
	void Foreground();
	bool Tick(float);
	TWeakObjectPtr<UApexGameInstance> Owner;
	TSharedPtr<IWebSocket> Socket;
	FTSTicker::FDelegateHandle Ticker;
	FString Phase, Room, Secret, Failure;
	uint32 Generation = 0;
	int32 Seat = -1, WinnerSeat = -1, RTT = -1, Sequence = 0, PingId = 0;
	bool bPrivate = false, bInRace = false, bReady = false, bRetry = false, bBackground = false;
	bool bOpponent = false, bHasPose = false, bWelcomed = false, bTravel = false;
	double Start = 0., LastRx = 0., LastPing = 0., RetryAt = 0., Deadline = 0., NextSample = 0.;
	double Times[2] = {};
	ApexNetTiming::Sync TimeSync;
	int32 Invalid = -1;
	bool bSentFinish = false;
	double PoseReceived = 0., PoseServer = 0., PoseStep = 0.;
	FVector Velocity = FVector::ZeroVector;
	FTransform Rival;
	float RivalFraction = 0.f;
};
