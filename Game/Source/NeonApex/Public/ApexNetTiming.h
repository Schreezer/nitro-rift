#pragma once
#include <algorithm>
#include <cmath>

namespace ApexNetTiming
{
	// Raise when a change makes races with older games unfair or broken, then
	// raise MIN_CLIENT on the service once the new builds are out.
	constexpr int ClientRevision = 1;

	// Whole minutes to show until races reopen. Never zero, never absurd.
	inline int WaitMinutes(double Seconds)
	{
		if (!(Seconds > 0.)) return 1;
		return int(std::ceil(std::min(Seconds, 31. * 86400.) / 60.));
	}

	// The first crossing must not wait for the next motion tick. Retries stay rate limited.
	inline bool Due(double Now, double Next, bool Finished, bool SentFinish)
	{
		return Now >= Next || (Finished && !SentFinish);
	}

	// The sender schedules ordinary samples at most once per 100 ms. A
	// network queue draining in less time does not make the car faster.
	// Keep the authoritative transform but discard discontinuous velocity.
	constexpr double SamplePeriod = .100;
	inline double PredictionStep(bool Consecutive, double RoomStep, double ReceiptGap)
	{
		if (!Consecutive || RoomStep < .060 || RoomStep > .190 || ReceiptGap < 0. || ReceiptGap >= .250) return 0.;
		return std::max(SamplePeriod, RoomStep);
	}

	// Never predict through a teleport, bunched frames or a pause. The total
	// extrapolation limit is below one normal pose interval and four metres.
	inline double Lead(double Age, double Step, double Speed, double ForwardDot)
	{
		if (Age < 0 || Step < .060 || Step > .190 || Speed < 100 || Speed > 12000 || ForwardDot < .90) return 0.;
		return std::min({Age, .080, 400. / Speed});
	}
	// Remove more of the filter delay on small corrections. Retain the
	// original damping on larger gaps after a hitch or late update.
	inline double BlendAlpha(double ErrorCm, double Delta)
	{
		const double Rate = 14. + 12. * std::clamp(1. - ErrorCm / 600., 0., 1.);
		return 1. - std::exp(-Rate * Delta);
	}
	inline bool Fresh(double LocalAge, double ServerAge)
	{
		return LocalAge >= 0. && LocalAge <= .75 && ServerAge < 1.;
	}

	// Motion-stamped poses carry the sender's shared-clock capture time and
	// velocity. The receiver then projects over the whole journey (upload,
	// room, download and waiting for a frame), not only the time since receipt.
	// Cosmetic only: standings, checkpoints and results never read this.
	struct Vec { double X = 0., Y = 0., Z = 0.; };
	constexpr double MaxLead = .350;        // s. Older poses hold at this horizon.
	constexpr double MaxAccel = 2500.;      // cm/s2, about 2.5 g. More is a hit or respawn.
	constexpr double MaxSpeed = 15000.;     // cm/s
	constexpr double MaxClimb = 150.;       // cm of predicted height either way

	// Acceleration between two stamped samples, or none across a discontinuity.
	inline Vec Accel(const Vec& From, const Vec& To, double Step)
	{
		if (!(Step >= .050 && Step <= .350)) return {};
		const Vec A{(To.X - From.X) / Step, (To.Y - From.Y) / Step, 0.};
		return std::hypot(A.X, A.Y) <= MaxAccel ? A : Vec{};
	}
	inline double Horizon(double Age) { return Age > 0. ? std::min(Age, MaxLead) : 0.; }
	// When steady braking brings the car to rest. It then stays there: never
	// roll it on at the old speed or predict it backwards.
	inline double StopTime(const Vec& V, const Vec& A)
	{
		const double Dot = A.X * V.X + A.Y * V.Y;
		return Dot < 0. ? (V.X * V.X + V.Y * V.Y) / -Dot : 1.e9;
	}
	// Offset from the received position after Age seconds.
	inline Vec Project(const Vec& V, const Vec& A, double Age)
	{
		const double Speed = std::hypot(V.X, V.Y);
		if (!(Speed >= 100. && Speed <= MaxSpeed)) return {};
		const double T = Horizon(Age);
		const double Roll = std::min(T, StopTime(V, A));
		const double H = .5 * Roll * Roll;
		return {V.X * Roll + A.X * H, V.Y * Roll + A.Y * H, std::clamp(V.Z * T, -MaxClimb, MaxClimb)};
	}
	// The projected car keeps turning. Ignore a spin, a flip or a reset.
	inline double YawRate(double From, double To, double Step)
	{
		if (!(Step >= .050 && Step <= .350)) return 0.;
		const double Rate = std::remainder(To - From, 360.) / Step;
		return std::abs(Rate) <= 150. ? Rate : 0.;
	}
	inline double YawLead(double Rate, double Age) { return std::clamp(Rate * Horizon(Age), -20., 20.); }
	// Speed of the projected point while it is still moving. The display filter
	// advances by this first, so it only has to remove prediction error and does
	// not trail a steady car by its own time constant.
	inline Vec Carry(const Vec& V, const Vec& A, double Age)
	{
		const double Speed = std::hypot(V.X, V.Y);
		if (Age < 0. || Age >= MaxLead || !(Speed >= 100. && Speed <= MaxSpeed)) return {};
		if (Age >= StopTime(V, A)) return {0., 0., V.Z};
		return {V.X + A.X * Age, V.Y + A.Y * Age, V.Z};
	}
	// Carried motion leaves only prediction error to remove, so correct it more
	// gently than BlendAlpha, which also has to chase the car.
	inline double SettleAlpha(double ErrorCm, double Delta)
	{
		const double Rate = 10. + 6. * std::clamp(1. - ErrorCm / 600., 0., 1.);
		return 1. - std::exp(-Rate * Delta);
	}

	// The starting car may remain on its grid spot only until its first
	// sample. Do not use the grid placeholder for ranking or rejoin recovery.
	inline bool ShowGrid(bool Connected, bool Seen, double SinceGo)
	{
		return Connected && !Seen && SinceGo >= 0. && SinceGo < .75;
	}

	// Initial probes are sent every second, but a valid reply can take
	// 1.5 s. Match its original timestamp rather than the most recent ping.
	struct Probes
	{
		struct Probe { int Id = 0; double Sent = 0.; };
		Probe Pending[4] = {};
		int LatestAck = 0;
		void Sent(int Id, double Now) { Pending[Id % 4] = {Id, Now}; }
		bool Reply(int Id, double Now, double& Trip)
		{
			if (Id <= LatestAck || Pending[Id % 4].Id != Id) return false;
			Trip = Now - Pending[Id % 4].Sent;
			LatestAck = Id;
			return true;
		}
	};

	// Reject initial map-load stalls. The shortest of the recent round trips is
	// the clock anchor. Rival positions depend on it, so a good sample ages out
	// only after newer ones exist: never fall back to one slow, lopsided trip.
	struct Sync
	{
		static constexpr int Keep = 8;
		static constexpr double Window = 40.;
		struct Trip { double At = 0., Length = 0., Offset = 0.; };
		Trip Recent[Keep] = {};
		int Count = 0;
		double Offset = 0.;
		bool Settled() const { return Count >= 4; }
		void Observe(double Now, double Length, double Server)
		{
			if (Length < 0 || Length >= 1.5) return;
			Recent[Count++ % Keep] = {Now, Length, Server - Now + Length * .5};
			const Trip* Best = nullptr;
			for (int I = 0; I < std::min(Count, Keep); ++I)
			{
				const Trip& T = Recent[I];
				if (Now - T.At <= Window && (!Best || T.Length <= Best->Length)) Best = &T;
			}
			Offset = Best->Offset;
		}
	};
}
