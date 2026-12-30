#pragma once
#include <algorithm>
#include <cmath>

namespace ApexNetTiming
{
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
	inline bool Fresh(double LocalAge, double ServerAge)
	{
		return LocalAge >= 0. && LocalAge <= .75 && ServerAge < 1.;
	}

	// Reject initial map-load stalls. Use the shortest recent round trip as
	// the clock anchor, never an arbitrary subsequent high-latency sample.
	struct Sync
	{
		double Best = 1.5;
		double Until = 0.;
		double Offset = 0.;
		void Observe(double Now, double Trip, double Server)
		{
			if (Trip < 0 || Trip >= 1.5) return;
			if (Now > Until) { Until = Now + 20.; Best = 1.5; }
			if (Trip > Best) return;
			Best = Trip;
			Offset = Server - Now + Trip * .5;
		}
	};
}
