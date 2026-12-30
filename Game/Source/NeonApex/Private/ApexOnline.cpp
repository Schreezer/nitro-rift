#include "ApexOnline.h"
#include "ApexGameInstance.h"
#include "ApexTypes.h"
#include "Dom/JsonObject.h"
#include "IWebSocket.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreDelegates.h"
#include "Misc/Parse.h"
#include "Misc/App.h"
#include "Serialization/JsonSerializer.h"
#include "WebSocketsModule.h"

namespace
{
	double Clock() { return FPlatformTime::Seconds(); }
	bool RoomCode(const FString& S)
	{
		if (S.Len() != 8) return false;
		for (TCHAR C : S) { if (C < '0' || C > '9') return false; }
		return true;
	}
	FString Endpoint()
	{
#if !UE_BUILD_SHIPPING
		if (FParse::Param(FCommandLine::Get(), TEXT("ApexOnlineStage")))
			return TEXT("wss://nitro-rift-races-stage.chiragmgg.workers.dev/v1/");
#endif
		return TEXT("wss://nitro-rift-races.chiragmgg.workers.dev/v1/");
	}
}

void FApexOnline::Init(UApexGameInstance* Instance)
{
	Owner = Instance;
	Ticker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateSP(this, &FApexOnline::Tick));
	FCoreDelegates::ApplicationWillEnterBackgroundDelegate.AddSP(this, &FApexOnline::Background);
	FCoreDelegates::ApplicationHasEnteredForegroundDelegate.AddSP(this, &FApexOnline::Foreground);
}

void FApexOnline::Shutdown()
{
	FTSTicker::GetCoreTicker().RemoveTicker(Ticker);
	FCoreDelegates::ApplicationWillEnterBackgroundDelegate.RemoveAll(this);
	FCoreDelegates::ApplicationHasEnteredForegroundDelegate.RemoveAll(this);
	Leave();
}

void FApexOnline::Quick()
{
	Leave();
	FString Path(TEXT("quick"));
#if !UE_BUILD_SHIPPING
	FString Pool;
	if (FParse::Param(FCommandLine::Get(), TEXT("ApexOnlineStage")) &&
		FParse::Value(FCommandLine::Get(), TEXT("ApexPool="), Pool) && RoomCode(Pool))
		Path += TEXT("?pool=") + Pool;
#endif
	Open(Path);
}
void FApexOnline::Create() { Leave(); bPrivate = true; Open(TEXT("create")); }
void FApexOnline::Join(const FString& Digits)
{
	Leave();
	if (!RoomCode(Digits)) { Fail(TEXT("Enter all 8 digits")); return; }
	bPrivate = true;
	Open(TEXT("join/") + Digits);
}

bool FApexOnline::StagingQA()
{
#if UE_BUILD_DEVELOPMENT
	return FParse::Param(FCommandLine::Get(), TEXT("ApexOnlineStage"));
#else
	return false;
#endif
}

void FApexOnline::Open(const FString& Path)
{
	Drop();
	if (!StagingQA())
	{
		const TCHAR* Args = FCommandLine::Get();
		if (FApp::UseFixedTimeStep() || FParse::Param(Args,TEXT("ApexAutoplay")) ||
			FParse::Param(Args,TEXT("ApexFlowTest")) || FCString::Stristr(Args,TEXT("-ApexDrive")) ||
			FCString::Stristr(Args,TEXT("-ApexOld")) || FParse::Param(Args,TEXT("UseFixedTimeStep")) ||
			FCString::Stristr(Args,TEXT("-ApexTimeDilation=")) || FCString::Stristr(Args,TEXT("-ApexWheelTest")) ||
			FCString::Stristr(Args,TEXT("-ApexKeys=")))
		{
			Fail(TEXT("Restart without test flags to race online."));
			return;
		}
	}
	if (!bRetry) Phase = TEXT("connecting");
	LastRx = Clock();
	FString Route, Invite;
	TMap<FString,FString> Headers;
	if (Path.Split(TEXT("/"), &Route, &Invite)) Headers.Add(TEXT("X-Nitro-Room"), Invite);
	else Route = Path;
	Socket = FWebSocketsModule::Get().CreateWebSocket(Endpoint() + Route, FString(TEXT("nitrorift.v1")), Headers);
	Socket->SetTextMessageMemoryLimit(4096);
	// Libwebsockets dispatches UE delegates on its game-thread tick. Ignore late
	// events after cancelling, leaving or replacing a connection.
	const uint32 Id = Generation;
	Socket->OnConnected().AddSPLambda(this, [this,Id]()
	{
		if (Generation != Id) return;
		if (bRetry)
		{
			TSharedRef<FJsonObject> Resume = MakeShared<FJsonObject>();
			Resume->SetStringField(TEXT("type"), TEXT("resume"));
			Resume->SetStringField(TEXT("token"), Secret);
			FString Frame;
			FJsonSerializer::Serialize(Resume, TJsonWriterFactory<TCHAR,TCondensedJsonPrintPolicy<TCHAR>>::Create(&Frame));
			Send(Frame);
		}
	});
	Socket->OnConnectionError().AddSPLambda(this, [this,Id](const FString&) { if (Generation == Id) Lost(); });
	Socket->OnClosed().AddSPLambda(this, [this,Id](int32,const FString&,bool) { if (Generation == Id) Lost(); });
	Socket->OnMessage().AddSPLambda(this, [this,Id](const FString& Frame) { if (Generation == Id) Message(Frame); });
	Socket->Connect();
}

void FApexOnline::Drop()
{
	++Generation;
	bWelcomed = false;
	bHasPose = false;
	bSentFinish = false;
	if (Socket) { Socket->Close(); Socket.Reset(); }
}

void FApexOnline::Leave()
{
	if (bWelcomed && !IsComplete()) Send(TEXT("{\"type\":\"leave\"}"));
	Drop();
	Phase.Reset(); Room.Reset(); Secret.Reset(); Failure.Reset();
	bInRace = bReady = bPrivate = bRetry = bHasPose = bOpponent = bTravel = false;
	Seat = WinnerSeat = RTT = Invalid = -1;
	Times[0] = Times[1] = Start = NextSample = Deadline = 0.;
	RivalFraction = 0.f;
}

void FApexOnline::Fail(const FString& Reason)
{
	Drop();
	Secret.Reset();
	Failure = Reason;
	bRetry = bTravel = bOpponent = false;
	UE_LOG(LogApex, Display, TEXT("ApexOnline: %s"), *Failure);
}

void FApexOnline::Lost()
{
	Drop();
	if (!IsBusy()) return;
	if (Secret.IsEmpty()) { Fail(TEXT("Could not connect. Check network and retry.")); return; }
	if (!bRetry) Deadline = Clock() + 30.;
	bRetry = true;
	RetryAt = Clock() + 1.5;
}

void FApexOnline::Background()
{
	bBackground = true;
	if (IsBusy()) Lost();
}

void FApexOnline::Foreground()
{
	bBackground = false;
	RetryAt = Clock();
}

bool FApexOnline::Tick(float)
{
	if (bBackground || !IsBusy()) return true;
	const double Now = Clock();
	if (bRetry && Now > Deadline) { Fail(TEXT("Reconnect timed out. Start a new race.")); return true; }
	if (!Socket)
	{
		if (bRetry && Now >= RetryAt) Open(TEXT("resume/") + Room);
		return true;
	}
	if (Now - LastRx > (bWelcomed ? (Phase == TEXT("loading") ? 120. : 15.) : 10.)) { Lost(); return true; }
	if (bWelcomed && Now - LastPing > (RTT < 0 ? 1. : 4.)) Ping();
	if (bTravel && bWelcomed && Owner.IsValid())
	{
		bTravel = false;
		bInRace = true;
		Owner->StartRace();
	}
	return true;
}

void FApexOnline::Send(const FString& Text)
{
	if (Socket && Socket->IsConnected()) Socket->Send(Text);
}
void FApexOnline::Ping()
{
	LastPing = Clock();
	Send(FString::Printf(TEXT("{\"type\":\"ping\",\"id\":%d}"), ++PingId));
}
void FApexOnline::Ready()
{
	bReady = true;
	if (bWelcomed && Phase == TEXT("loading")) Send(TEXT("{\"type\":\"ready\"}"));
}

void FApexOnline::Message(const FString& Text)
{
	TSharedPtr<FJsonObject> Obj;
	if (Text.Len() > 2048 || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Obj) || !Obj)
	{ Fail(TEXT("Unexpected server message")); return; }
	const double Now = Clock();
	LastRx = Now;
	FString Type;
	Obj->TryGetStringField(TEXT("type"), Type);
	if (Type == TEXT("error"))
	{
		FString Why;
		Obj->TryGetStringField(TEXT("reason"), Why);
		if (Why == TEXT("timeout") || Why == TEXT("expired")) Fail(TEXT("Race timed out. Try again."));
		else if (Why == TEXT("cancelled")) Fail(TEXT("Other driver left. Try again."));
		else if (Why == TEXT("room_unavailable")) Fail(TEXT("Room full or unavailable. Check the code."));
		else if (Why == TEXT("invalid_resume")) Fail(TEXT("Race session expired."));
		else Fail(TEXT("Online race unavailable. Please retry."));
		return;
	}
	double Timestamp;
	if (!Obj->TryGetNumberField(TEXT("now"), Timestamp)) { Fail(TEXT("Server clock unavailable")); return; }
	if (Type == TEXT("welcome"))
	{
		FString Key, CodeValue;
		int32 Player;
		if (!Obj->TryGetStringField(TEXT("code"),CodeValue) || !RoomCode(CodeValue) ||
			!Obj->TryGetStringField(TEXT("token"),Key) || Key.IsEmpty() ||
			!Obj->TryGetNumberField(TEXT("slot"),Player) || (Player != 0 && Player != 1) ||
			(bRetry && (Seat != Player || Room != CodeValue)))
		{ Fail(TEXT("Room unavailable")); return; }
		Seat = Player; Secret = Key; Room = CodeValue;
		bWelcomed = true; bRetry = false;
		TimeSync = {};
		TimeSync.Offset = Timestamp / 1000. - Now;
#if !UE_BUILD_SHIPPING
		UE_LOG(LogApex, Log, TEXT("ApexOnline: ingress %s placement %s"), *Obj->GetStringField(TEXT("colo")), *Obj->GetStringField(TEXT("region")));
#endif
		RTT = -1;
		Ping();
		UE_LOG(LogApex, Display, TEXT("ApexOnline: seat %d connected"), Seat);
		return;
	}
	if (!bWelcomed) return;
	if (Type == TEXT("pong"))
	{
		int32 Id;
		if (Obj->TryGetNumberField(TEXT("id"), Id) && Id == PingId)
		{
			const double Trip = Now - LastPing;
			// Keep slow samples visible in diagnostics even when excluded from clock alignment.
			TimeSync.Observe(Now, Trip, Timestamp / 1000.);
			const int32 SampleMs = FMath::RoundToInt32(Trip * 1000.);
			if (Trip < 1.5 || RTT >= 0) RTT = SampleMs;
			UE_LOG(LogApex, Log, TEXT("ApexOnline: RTT %d ms"), SampleMs);
#if !UE_BUILD_SHIPPING
			if (StagingQA() && bHasPose)
			{
				UE_LOG(LogApex, Log, TEXT("ApexOnline: latest pose since-receipt=%.1f ms estimated-room-age=%.1f ms"),
					(Now-PoseReceived)*1000.,(Now+TimeSync.Offset-PoseServer)*1000.);
			}
#endif
		}
		return;
	}
	if (Type == TEXT("state"))
	{
		const TArray<TSharedPtr<FJsonValue>>* Connected = nullptr;
		const TArray<TSharedPtr<FJsonValue>>* Durations = nullptr;
		if (!Obj->TryGetStringField(TEXT("phase"),Phase) || !Obj->TryGetNumberField(TEXT("startAt"),Start) ||
			!Obj->TryGetArrayField(TEXT("connected"),Connected) || Connected->Num()!=2 ||
			!Obj->TryGetArrayField(TEXT("times"),Durations) || Durations->Num()!=2 ||
			!Obj->TryGetNumberField(TEXT("winner"),WinnerSeat))
		{ Fail(TEXT("Incompatible race server")); return; }
		Start /= 1000.;
		Obj->TryGetNumberField(TEXT("invalid"),Invalid);
		bOpponent = (*Connected)[1-Seat]->AsBool();
		if (!bOpponent) bHasPose = false;
		for (int32 I=0; I<2; ++I)
		{
			double Ms = (*Durations)[I]->AsNumber();
			Times[I] = Ms > 0 ? Ms / 1000. : Ms;
		}
		UE_LOG(LogApex, Display, TEXT("ApexOnline: %s slot=%d winner=%d times=%.3f,%.3f"), *Phase, Seat, WinnerSeat, Times[0], Times[1]);
		if (IsComplete()) { Drop(); Secret.Reset(); return; }
		if (Phase == TEXT("loading"))
		{
			bTravel = !bInRace;
			const auto& Flags = Obj->GetArrayField(TEXT("ready"));
			if (bReady && Flags.Num()==2 && !Flags[Seat]->AsBool()) Ready();
		}
		return;
	}
	if (Type == TEXT("pose"))
	{
		const FVector Position(Obj->GetNumberField(TEXT("x")),Obj->GetNumberField(TEXT("y")),Obj->GetNumberField(TEXT("z")));
		const FRotator Rotation(Obj->GetNumberField(TEXT("pitch")),Obj->GetNumberField(TEXT("yaw")),Obj->GetNumberField(TEXT("roll")));
		if (Position.ContainsNaN() || Rotation.ContainsNaN() || Position.SizeSquared() > 1.e13) return;
		const double Stamp = Timestamp / 1000.;
		PoseStep = bHasPose ? Stamp - PoseServer : 0.;
		Velocity = FVector::ZeroVector;
		if (PoseStep >= .06 && PoseStep <= .19 && Now - PoseReceived < .25)
		{
			Velocity = (Position - Rival.GetLocation()) / PoseStep;
			Velocity.Z = 0.;
		}
		PoseServer = Stamp;
		PoseReceived = Now;
		Rival = FTransform(Rotation,Position);
		RivalFraction = FMath::Clamp(float(Obj->GetNumberField(TEXT("progress"))),0.f,1.f);
		bHasPose = true;
	}
}

double FApexOnline::SecondsToStart() const { return Start > 0 ? Start - Clock() - TimeSync.Offset : 999.; }
bool FApexOnline::OpponentConnected() const
{
	const double Now = Clock();
	if (!bOpponent || bRetry) return false;
	if (!bHasPose) return !bInRace || SecondsToStart() > 0.;
	return ApexNetTiming::Fresh(Now - PoseReceived, Now + TimeSync.Offset - PoseServer);
}
bool FApexOnline::GetOpponent(FTransform& Pose, float& Fraction) const
{
	if (!bHasPose || !OpponentConnected()) return false;
	Pose = Rival; Fraction = RivalFraction;
	// Only the cosmetic rival moves ahead between packets. Never predict standings or height.
	const double Dot = FVector::DotProduct(Rival.GetRotation().GetForwardVector(), Velocity.GetSafeNormal());
	Pose.AddToTranslation(Velocity * ApexNetTiming::Lead(Clock()-PoseReceived,PoseStep,Velocity.Size(),Dot));
	return true;
}
void FApexOnline::Sample(const FTransform& Pose, float Fraction, bool bFinished)
{
	const double Now = Clock();
	if (!bWelcomed || !bInRace || Start <= 0 || SecondsToStart() > 0 || !ApexNetTiming::Due(Now,NextSample,bFinished,bSentFinish) || Pose.ContainsNaN()) return;
	bSentFinish |= bFinished;
	NextSample = Now + .1;
	const FVector P = Pose.GetLocation();
	const FRotator R = Pose.Rotator();
	Send(FString::Printf(TEXT("{\"type\":\"pose\",\"seq\":%d,\"x\":%.1f,\"y\":%.1f,\"z\":%.1f,\"pitch\":%.2f,\"yaw\":%.2f,\"roll\":%.2f,\"progress\":%.7f}"),
		++Sequence,P.X,P.Y,P.Z,R.Pitch,R.Yaw,R.Roll,bFinished ? 1. : FMath::Clamp(double(Fraction),0.,.999999)));
}

FString FApexOnline::Status() const
{
	if (IsFailed()) return Failure;
	if (bRetry) return TEXT("Reconnecting...");
	if (IsComplete()) return TEXT("Race complete");
	if (Phase == TEXT("connecting")) return TEXT("Connecting...");
	if (Phase == TEXT("waiting")) return bPrivate ? TEXT("Waiting for driver") : TEXT("Finding a rival...");
	if (Phase == TEXT("loading")) return TEXT("Waiting for both cars");
	if (bInRace && !bOpponent) return TEXT("Rival disconnected");
	if (bInRace && !OpponentConnected()) return TEXT("Waiting for rival data");
	return TEXT("Online");
}
