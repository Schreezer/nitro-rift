#include "ApexOnline.h"
#include "ApexOnlineGrid.h"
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
	bool LocalRequested()
	{
		return FCString::Stristr(FCommandLine::Get(), TEXT("-ApexLoopback=")) != nullptr;
	}
	FString Endpoint(bool bDirect)
	{
		if (LocalRequested())
		{
#if UE_BUILD_DEVELOPMENT && WITH_EDITOR
			int32 Port = 0;
			if (FApexOnline::LocalQA() && FParse::Value(FCommandLine::Get(), TEXT("ApexLoopback="), Port)
				&& Port >= 1024 && Port <= 65535)
				return FString::Printf(TEXT("ws://127.0.0.1:%d/v2/"), Port);
#endif
			return FString();
		}
		// Both names lead to the same Worker and rooms. Some ISPs carry workers.dev
		// to another continent, so enter through the Pages address first.
#if !UE_BUILD_SHIPPING
		if (FParse::Param(FCommandLine::Get(), TEXT("ApexOnlineStage")))
		{
			return bDirect ? TEXT("wss://nitro-rift-races-stage.chiragmgg.workers.dev/v2/")
				: TEXT("wss://nitro-rift-stage.pages.dev/v2/");
		}
#endif
		return bDirect ? TEXT("wss://nitro-rift-races.chiragmgg.workers.dev/v2/")
			: TEXT("wss://nitro-rift-online.pages.dev/v2/");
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
	if (UsesGrid() &&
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

bool FApexOnline::IsAvailable()
{
	// The one switch for online play in every build. The service can also pause itself.
	static constexpr bool bPublicOnline = true;
	return bPublicOnline || StagingQA();
}

bool FApexOnline::LocalQA()
{
#if UE_BUILD_DEVELOPMENT && WITH_EDITOR
	return LocalRequested() && FParse::Param(FCommandLine::Get(), TEXT("nullrhi"))
		&& FParse::Param(FCommandLine::Get(), TEXT("ApexTestQuickMatch"));
#else
	return false;
#endif
}

bool FApexOnline::UsesGrid()
{
	// Every build speaks protocol v2, 2-8 drivers. v1 was never released.
	return true;
}

bool FApexOnline::StagingQA()
{
	// Development builds only: permits scripted driving and extra logging.
	// -ApexOnlineLive does the same against the public service.
#if UE_BUILD_DEVELOPMENT
	return LocalQA() || FParse::Param(FCommandLine::Get(), TEXT("ApexOnlineStage"))
		|| FParse::Param(FCommandLine::Get(), TEXT("ApexOnlineLive"));
#else
	return false;
#endif
}

void FApexOnline::Open(const FString& Path)
{
	Drop();
	// Every connection, reconnects included, is opened here.
	if (!IsAvailable()) { Fail(TEXT("Online races are not available in this version.")); return; }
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
	// Lets the service ask a game that is too old to race fairly to update.
	Headers.Add(TEXT("X-Nitro-Client"), FString::FromInt(ApexNetTiming::ClientRevision));
	Entry = Path;
	const FString Base = Endpoint(bDirect);
	if (Base.IsEmpty()) { Fail(TEXT("Local fixture unavailable")); return; }
	Socket = FWebSocketsModule::Get().CreateWebSocket(Base + Route, FString(UsesGrid() ? TEXT("nitrorift.v2") : TEXT("nitrorift.v1")), Headers);
	Socket->SetTextMessageMemoryLimit(4096);
	// Libwebsockets dispatches UE delegates on its game-thread tick. Ignore late
	// events after cancelling, leaving or replacing a connection.
	const uint32 Id = Generation;
	Socket->OnConnected().AddSPLambda(this, [this,Id]()
	{
		if (Generation != Id) return;
		bUpgraded = true;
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
	Socket->OnConnectionError().AddSPLambda(this, [this,Id](const FString&) { if (Generation == Id) ConnectFailed(); });
	Socket->OnClosed().AddSPLambda(this, [this,Id](int32 Code,const FString&,bool)
	{
		if (Generation != Id) return;
		Lost();
		// The locked grid moved closer to its drivers. Take the same seat there now.
		if (Code == 4001 && bRetry) RetryAt = Clock();
	});
	Socket->OnMessage().AddSPLambda(this, [this,Id](const FString& Frame) { if (Generation == Id) Message(Frame); });
	Socket->Connect();
}

void FApexOnline::Drop()
{
	++Generation;
	bWelcomed = bUpgraded = false;
	PendingPings = {};
	for (FDriver& D : Drivers) { D.bHasPose = false; }
	bSentFinish = false;
	if (Socket) { Socket->Close(); Socket.Reset(); }
}

void FApexOnline::Leave()
{
	if (bWelcomed && !IsComplete()) Send(TEXT("{\"type\":\"leave\"}"));
	Drop();
	Phase.Reset(); Room.Reset(); Secret.Reset(); Failure.Reset();
	bInRace = bReady = bPrivate = bRetry = bTravel = bTriedOther = false;
	Seat = WinnerSeat = RTT = -1;
	LockAt = RoundEnd = Start = NextSample = Deadline = 0.;
	Drivers.Reset();
}

void FApexOnline::Fail(const FString& Reason)
{
	Drop();
	Secret.Reset();
	Failure = Reason;
	bRetry = bTravel = false;
	UE_LOG(LogApex, Display, TEXT("ApexOnline: %s"), *Failure);
}

// The handshake never completed, so no seat is held under a token we know.
// Try the other hostname once for a new entry, or alternate while resuming.
void FApexOnline::ConnectFailed()
{
	const bool bHasOther = UsesGrid() && !LocalQA();
	if (bHasOther) bDirect = !bDirect;
	if (bHasOther && IsBusy() && Secret.IsEmpty() && !bTriedOther)
	{
		bTriedOther = true;
		const FString Path = Entry;
		Open(Path);
		return;
	}
	Lost();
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
	if (Now - LastRx > (bWelcomed ? (Phase == TEXT("loading") ? 120. : 15.) : 10.))
	{
		// A handshake that never finished is a route problem: use the other name.
		// Once upgraded the room may hold a seat, so never enter a second time.
		if (bUpgraded) Lost(); else ConnectFailed();
		return true;
	}
	if (bWelcomed && Now - LastPing > (TimeSync.Settled() ? 4. : 1.)) Ping();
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
	PendingPings.Sent(++PingId, LastPing);
	Send(FString::Printf(TEXT("{\"type\":\"ping\",\"id\":%d}"), PingId));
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
		// A long stall can also deliver its backlog as an apparent flood. Both
		// closures leave the seat reserved for 30 seconds.
		if ((Why == TEXT("idle") || Why == TEXT("rate_limit")) && bWelcomed && IsBusy() && !Secret.IsEmpty())
		{
#if UE_BUILD_DEVELOPMENT && WITH_EDITOR
			if (LocalQA()) UE_LOG(LogApex, Display, TEXT("ApexLink: %s seat reserved, reconnecting"), *Why);
#endif
			// The room reserves a disconnected seat. Never retry an explicit
			// rejection, expired race or a connection replaced elsewhere.
			Lost();
			return;
		}
		if (Why == TEXT("timeout") || Why == TEXT("expired")) Fail(TEXT("Race timed out. Try again."));
		else if (Why == TEXT("cancelled")) Fail(TEXT("Too few drivers. Try again."));
		else if (Why == TEXT("room_unavailable")) Fail(TEXT("Room full or unavailable. Check the code."));
		else if (Why == TEXT("invalid_resume")) Fail(TEXT("Race session expired."));
		else if (Why == TEXT("daily_limit"))
		{
			double Seconds = 0.;
			Obj->TryGetNumberField(TEXT("retryIn"), Seconds);
			const int32 Minutes = ApexNetTiming::WaitMinutes(Seconds);
			const FString Wait = Minutes >= 2880 ? FString::Printf(TEXT("%d days"), Minutes / 1440)
				: Minutes >= 60 ? FString::Printf(TEXT("%dh %02dm"), Minutes / 60, Minutes % 60) : FString::Printf(TEXT("%d min"), Minutes);
			Fail(FString::Printf(TEXT("Today's free online races are all used. New races open in %s. You can still race offline."), *Wait));
		}
		else if (Why == TEXT("busy")) Fail(TEXT("All online rooms are busy. Try again in a few minutes."));
		else if (Why == TEXT("rate_limit")) Fail(TEXT("Too many attempts. Wait a minute, then try again."));
		else if (Why == TEXT("update")) Fail(TEXT("This version is too old to race online. Update Nitro Rift to play."));
		else if (Why == TEXT("closed")) Fail(TEXT("Online races are paused right now. Please try later."));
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
			!Obj->TryGetNumberField(TEXT("slot"),Player) || (Player < 0 || Player >= ApexOnlineGrid::MaxDrivers) ||
			(bRetry && ((bInRace && Seat != Player) || Room != CodeValue)))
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
		double Trip;
		if (Obj->TryGetNumberField(TEXT("id"), Id) && PendingPings.Reply(Id, Now, Trip))
		{
			// Keep slow samples visible in diagnostics even when excluded from clock alignment.
			TimeSync.Observe(Now, Trip, Timestamp / 1000.);
			const int32 SampleMs = FMath::RoundToInt32(Trip * 1000.);
			if (Trip < 1.5 || RTT >= 0) RTT = SampleMs;
			UE_LOG(LogApex, Log, TEXT("ApexOnline: RTT %d ms"), SampleMs);
#if !UE_BUILD_SHIPPING
			if (StagingQA())
			{
				for (const FDriver& D : Drivers)
				{
					if (!D.bHasPose) { continue; }
					UE_LOG(LogApex, Log, TEXT("ApexOnline: latest pose since-receipt=%.1f ms estimated-room-age=%.1f ms"),
						(Now-D.Received)*1000.,(Now+TimeSync.Offset-D.Server)*1000.);
					break;
				}
			}
#endif
		}
		return;
	}
	if (Type == TEXT("state"))
	{
		using FValues = TArray<TSharedPtr<FJsonValue>>;
		const FValues *Connected = nullptr, *Durations = nullptr, *Places = nullptr, *Flags = nullptr, *Out = nullptr;
		const bool bGrid = UsesGrid();
		int32 NewSeat = Seat, Invalid = -1;
		if (!bGrid) Obj->TryGetNumberField(TEXT("invalid"),Invalid);
		if (!Obj->TryGetStringField(TEXT("phase"),Phase) || !Obj->TryGetNumberField(TEXT("startAt"),Start) ||
			!Obj->TryGetNumberField(TEXT("winner"),WinnerSeat) ||
			(bGrid && (!Obj->TryGetNumberField(TEXT("slot"),NewSeat) || !Obj->TryGetNumberField(TEXT("lockAt"),LockAt) ||
				!Obj->TryGetNumberField(TEXT("deadline"),RoundEnd) || !Obj->TryGetArrayField(TEXT("places"),Places) ||
				!Obj->TryGetArrayField(TEXT("out"),Out))) ||
			!Obj->TryGetArrayField(TEXT("connected"),Connected) || !Obj->TryGetArrayField(TEXT("times"),Durations) ||
			!Obj->TryGetArrayField(TEXT("ready"),Flags))
		{ Fail(TEXT("Incompatible race server")); return; }
		const int32 N = Connected->Num();
		if (N > ApexOnlineGrid::MaxDrivers || !Connected->IsValidIndex(NewSeat) ||
			Durations->Num()!=N || Flags->Num()!=N || (bGrid ? (Places->Num()!=N || Out->Num()!=N) : N!=2) ||
			WinnerSeat < -1 || WinnerSeat >= N || (Phase != TEXT("waiting") && N < 2) ||
			(bInRace && (N != Count() || NewSeat != Seat)))
		{ Fail(TEXT("Invalid race grid")); return; }
		Seat = NewSeat;
		Drivers.SetNum(N);
		Start /= 1000.; LockAt /= 1000.; RoundEnd /= 1000.;
		for (int32 I=0; I<N; ++I)
		{
			FDriver& D = Drivers[I];
			double Ms, Rank = 0.;
			FString Reason;
			if (!(*Connected)[I]->TryGetBool(D.bConnected) || !(*Durations)[I]->TryGetNumber(Ms) ||
				(bGrid && (!(*Places)[I]->TryGetNumber(Rank) || !(*Out)[I]->TryGetString(Reason))) ||
				!(Rank >= 0. && Rank <= N) || !(Ms >= -1. && Ms <= 600000.))
			{ Fail(TEXT("Invalid race data")); return; }
			D.Place = int32(Rank);
			if (!bGrid && IsComplete()) D.Place = (WinnerSeat == I || Ms > 0.) ? 1 : 0;
			D.bInvalid = bGrid ? Reason == TEXT("invalid") : Invalid == I;
			D.Time = Ms > 0 ? Ms / 1000. : Ms;
			if (!D.bConnected || Ms != 0.) D.bHasPose = false;
		}
#if !UE_BUILD_SHIPPING
		if (StagingQA())
		{
			FString DurationsText, PlacesText;
			for (const FDriver& D : Drivers)
			{
				if (!DurationsText.IsEmpty()) { DurationsText += TEXT(","); PlacesText += TEXT(","); }
				DurationsText += FString::Printf(TEXT("%.3f"), D.Time);
				PlacesText += FString::FromInt(D.Place);
			}
			UE_LOG(LogApex, Display, TEXT("ApexOnline: %s slot=%d winner=%d times=%s places=%s"), *Phase, Seat, WinnerSeat, *DurationsText, *PlacesText);
		}
#endif
		if (IsComplete()) { Drop(); Secret.Reset(); return; }
		if (TimeFor(Seat)<0.) { Fail(IsInvalid(Seat) ? TEXT("Lap unverified. Try again.") : TEXT("Race entry expired.")); return; }
		if (Phase == TEXT("loading"))
		{
			bTravel = !bInRace;
			if (bReady && !(*Flags)[Seat]->AsBool()) Ready();
		}
		return;
	}
	if (Type == TEXT("pose"))
	{
		int32 Index;
		if (!Obj->TryGetNumberField(TEXT("slot"), Index) || Index == Seat || !Drivers.IsValidIndex(Index)) return;
		FDriver& D = Drivers[Index];
		if (!D.bConnected || D.Time != 0.) return;
		const FVector Position(Obj->GetNumberField(TEXT("x")),Obj->GetNumberField(TEXT("y")),Obj->GetNumberField(TEXT("z")));
		const FRotator Rotation(Obj->GetNumberField(TEXT("pitch")),Obj->GetNumberField(TEXT("yaw")),Obj->GetNumberField(TEXT("roll")));
		if (Position.ContainsNaN() || Rotation.ContainsNaN() || Position.SizeSquared() > 1.e13) return;
		const double Stamp = Timestamp / 1000.;
		int32 PoseSequence = -1;
		const bool bSequenced = Obj->TryGetNumberField(TEXT("seq"), PoseSequence) && PoseSequence >= 0;
		const bool bAdjacent = bSequenced && PoseSequence > 0 && D.LastSequence == PoseSequence - 1;
		D.Step = ApexNetTiming::PredictionStep(D.bHasPose && bAdjacent, Stamp - D.Server, Now - D.Received);
		D.LastSequence = bSequenced ? PoseSequence : -1;
		D.Velocity = FVector::ZeroVector;
		if (D.Step > 0.)
		{
			D.Velocity = (Position - D.Pose.GetLocation()) / D.Step;
			D.Velocity.Z = 0.;
		}
		// Optional motion stamp. The room bounds the age and never uses it.
		double Age = 0.;
		ApexNetTiming::Vec Motion;
		const bool bStamped = Obj->TryGetNumberField(TEXT("age"), Age) && Obj->TryGetNumberField(TEXT("vx"), Motion.X) &&
			Obj->TryGetNumberField(TEXT("vy"), Motion.Y) && Obj->TryGetNumberField(TEXT("vz"), Motion.Z) &&
			Age >= 0. && Age <= 1000. && FMath::IsFinite(Motion.X) && FMath::IsFinite(Motion.Y) && FMath::IsFinite(Motion.Z);
		const double Captured = Stamp - Age / 1000.;
		const double Between = D.bHasPose && D.bStamped && bStamped ? Captured - D.Captured : 0.;
		D.Accel = ApexNetTiming::Accel(D.Motion, Motion, Between);
		D.Turn = ApexNetTiming::YawRate(D.Pose.Rotator().Yaw, Rotation.Yaw, Between);
		D.bStamped = bStamped;
		D.Motion = Motion;
		D.Captured = Captured;
		D.Server = Stamp;
		D.Received = Now;
		D.Pose = FTransform(Rotation,Position);
		D.Fraction = FMath::Clamp(float(Obj->GetNumberField(TEXT("progress"))),0.f,1.f);
		D.bHasPose = D.bSeen = true;
	}
}

double FApexOnline::SecondsToStart() const { return Start > 0 ? Start - Clock() - TimeSync.Offset : 999.; }
bool FApexOnline::ShowStartingCar(int32 Index) const
{
	if (!Drivers.IsValidIndex(Index) || Index == Seat || bRetry || Start <= 0.) return false;
	const FDriver& D = Drivers[Index];
	return ApexNetTiming::ShowGrid(D.bConnected && D.Time == 0., D.bSeen, -SecondsToStart());
}

bool FApexOnline::OpponentConnected(int32 Index) const
{
	if (!Drivers.IsValidIndex(Index) || Index == Seat) return false;
	const FDriver& D = Drivers[Index];
	const double Now = Clock();
	if (!D.bConnected || D.Time != 0. || bRetry) return false;
	if (!D.bHasPose) return !bInRace || SecondsToStart() > 0.;
	return ApexNetTiming::Fresh(Now - D.Received, Now + TimeSync.Offset - D.Server);
}
bool FApexOnline::GetOpponent(int32 Index, FTransform& Pose, float& Fraction, FVector& Travel, bool& bStamped) const
{
	Travel = FVector::ZeroVector;
	bStamped = false;
	if (!OpponentConnected(Index)) return false;
	const FDriver& D = Drivers[Index];
	if (!D.bHasPose) return false;
	Pose = D.Pose; Fraction = D.Fraction;
	if (D.bStamped)
	{
		// Show the rival where it should be now, not where it was one journey ago.
		const double Age = Clock() + TimeSync.Offset - D.Captured;
		const ApexNetTiming::Vec Ahead = ApexNetTiming::Project(D.Motion, D.Accel, Age);
		const ApexNetTiming::Vec Move = ApexNetTiming::Carry(D.Motion, D.Accel, Age);
		FRotator Facing = Pose.Rotator();
		Facing.Yaw += ApexNetTiming::YawLead(D.Turn, Age);
		Pose.SetRotation(Facing.Quaternion());
		Pose.AddToTranslation(FVector(Ahead.X, Ahead.Y, Ahead.Z));
		Travel = FVector(Move.X, Move.Y, Move.Z);
		bStamped = true;
		return true;
	}
	// Rivals on an earlier client. Never predict standings or height.
	const double Dot = FVector::DotProduct(D.Pose.GetRotation().GetForwardVector(), D.Velocity.GetSafeNormal());
	Pose.AddToTranslation(D.Velocity * ApexNetTiming::Lead(Clock()-D.Received,D.Step,D.Velocity.Size(),Dot));
	return true;
}
int32 FApexOnline::LiveRivals() const
{
	int32 Live = 0;
	for (int32 I=0; I<Count(); ++I) { if (OpponentConnected(I)) ++Live; }
	return Live;
}
void FApexOnline::Sample(const FTransform& Pose, const FVector& Velocity, float Fraction, bool bFinished)
{
	const double Now = Clock();
	if (!bWelcomed || !bInRace || TimeFor(Seat) != 0. || Start <= 0 || SecondsToStart() > 0 || !ApexNetTiming::Due(Now,NextSample,bFinished,bSentFinish) || Pose.ContainsNaN() || Velocity.ContainsNaN()) return;
	bSentFinish |= bFinished;
	NextSample = Now + ApexNetTiming::SamplePeriod;
	const FVector P = Pose.GetLocation();
	const FRotator R = Pose.Rotator();
	Send(FString::Printf(TEXT("{\"type\":\"pose\",\"seq\":%d,\"x\":%.1f,\"y\":%.1f,\"z\":%.1f,\"pitch\":%.2f,\"yaw\":%.2f,\"roll\":%.2f,\"progress\":%.7f,\"at\":%.0f,\"vx\":%.0f,\"vy\":%.0f,\"vz\":%.0f}"),
		++Sequence,P.X,P.Y,P.Z,R.Pitch,R.Yaw,R.Roll,bFinished ? 1. : FMath::Clamp(double(Fraction),0.,.999999),
		(Now + TimeSync.Offset) * 1000.,Velocity.X,Velocity.Y,Velocity.Z));
}

FString FApexOnline::Status() const
{
	if (IsFailed()) return Failure;
	if (bRetry) return TEXT("Reconnecting...");
	if (IsComplete()) return TEXT("Race complete");
	if (Phase == TEXT("connecting")) return TEXT("Connecting...");
	const double Now = Clock()+TimeSync.Offset;
	if (Phase == TEXT("waiting"))
	{
		if (!UsesGrid()) return TEXT("Waiting for a rival");
		int32 Live = 0;
		for (const FDriver& D : Drivers) { if (D.bConnected) ++Live; }
		if (LockAt > 0.) return FString::Printf(TEXT("%d/8 drivers   /   Grid locks in %ds"), Live, FMath::Max(0, FMath::CeilToInt32(LockAt-Now)));
		return FString::Printf(TEXT("%d/8 drivers   /   Waiting for 2"), Live);
	}
	if (Phase == TEXT("loading")) return FString::Printf(TEXT("Loading grid   /   %d drivers"), Count());
	if (Phase == TEXT("countdown")) return FString::Printf(TEXT("%d drivers ready"), Count());
	for (const FDriver& D : Drivers)
	{
		if (UsesGrid() && D.Time > 0.) return FString::Printf(TEXT("Finish window   /   %ds"), FMath::Max(0, FMath::CeilToInt32(RoundEnd-Now)));
	}
	const int32 Live = LiveRivals();
	if (!Live) return TEXT("Waiting for rivals");
	return FString::Printf(TEXT("%d/%d rivals live"), Live, Count()-1);
}
