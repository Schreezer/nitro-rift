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
	void Sample(const FTransform& Pose, const FVector& Velocity, float Fraction, bool bFinished);
	// Travel is the projected velocity when the rival stamps its motion, else zero.
	bool GetOpponent(int32 Index, FTransform& Pose, float& Fraction, FVector& Travel, bool& bStamped) const;
	bool IsOnlineRace() const { return bInRace; }
	bool IsComplete() const { return Phase == TEXT("results"); }
	bool IsFailed() const { return !Failure.IsEmpty(); }
	bool IsBusy() const { return !Phase.IsEmpty() && !IsComplete() && !IsFailed(); }
	bool IsPrivate() const { return bPrivate; }
	bool ShowStartingCar(int32 Index) const;
	bool OpponentConnected(int32 Index) const;
	int32 LiveRivals() const;
	int32 Count() const { return Drivers.Num(); }
	int32 Place(int32 Index) const { return Drivers.IsValidIndex(Index) ? Drivers[Index].Place : 0; }
	bool IsInvalid(int32 Index) const { return Drivers.IsValidIndex(Index) && Drivers[Index].bInvalid; }
	/** Online play is switched off for players in this release. Only the QA switches (-ApexOnlineStage, the
	 *  loopback fixture) turn it on. Set the constant in ApexOnline.cpp once the service is cleared for the public. */
	static bool IsAvailable();
	static bool StagingQA();
	static bool UsesGrid();
	static bool LocalQA();
	FString Code() const { return Room; }
	FString Status() const;
	int32 Slot() const { return Seat; }
	int32 Winner() const { return WinnerSeat; }
	int32 PingMs() const { return RTT; }
	double TimeFor(int32 Index) const { return Drivers.IsValidIndex(Index) ? Drivers[Index].Time : 0.; }
	double SecondsToStart() const;
	double RoomTime() const { return FPlatformTime::Seconds() + TimeSync.Offset; }
private:
#if !UE_BUILD_SHIPPING
	// A disconnected test session exercises the same stock-car and settlement gates.
	friend struct FApexCareerCheck;
#endif
	void Open(const FString& Path);
	void ConnectFailed();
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
	FString Phase, Room, Secret, Failure, Entry;
	bool bUpgraded = false; // the handshake finished, so a seat may exist even before welcome
	bool bDirect = false, bTriedOther = false; // which of the two staging hostnames, both the same rooms
	uint32 Generation = 0;
	int32 Seat = -1, WinnerSeat = -1, RTT = -1, Sequence = 0, PingId = 0;
	bool bPrivate = false, bInRace = false, bReady = false, bRetry = false, bBackground = false;
	bool bWelcomed = false, bTravel = false;
	double Start = 0., LastRx = 0., LastPing = 0., RetryAt = 0., Deadline = 0., NextSample = 0.;
	ApexNetTiming::Sync TimeSync;
	ApexNetTiming::Probes PendingPings;
	bool bSentFinish = false;
	double LockAt = 0., RoundEnd = 0.;
	struct FDriver
	{
		int32 Place = 0, LastSequence = -1;
		bool bConnected = false, bHasPose = false, bSeen = false, bInvalid = false;
		double Time = 0., Received = 0., Server = 0., Step = 0.;
		bool bStamped = false;
		double Captured = 0., Turn = 0.; // shared clock s, deg/s
		ApexNetTiming::Vec Motion, Accel;
		FVector Velocity = FVector::ZeroVector;
		FTransform Pose = FTransform::Identity;
		float Fraction = 0.f;
	};
	TArray<FDriver> Drivers;
};
