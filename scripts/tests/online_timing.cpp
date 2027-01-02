#include "../../Game/Source/NeonApex/Public/ApexNetTiming.h"
#include <cassert>
#include <cstdio>

using namespace ApexNetTiming;
int main()
{
	assert(!Due(.001,.1,false,false));
	assert(Due(.001,.1,true,false));
	assert(!Due(.002,.1,true,true));
	assert(Due(.1,.1,true,true));
	// Two consecutive 100 ms steps from the staging trace were stamped
	// 67 and 69 ms apart. Both would invent forward velocity.
	for (const double PacketStep : {.067, .069, .100, .120})
	{
		const double Step = PredictionStep(true,PacketStep,.080);
		assert(Step == std::max(.100, PacketStep));
		assert(450./Step <= 4500.);
	}
	assert(!PredictionStep(false,.1,.1)); // skipped or reset sequence
	assert(!PredictionStep(true,.04,.1));
	assert(!PredictionStep(true,.20,.1));
	assert(!PredictionStep(true,.1,.25));
	assert(!PredictionStep(true,.1,-.01));
	Sync s;
	s.Observe(12,1.984,111);
	assert(s.Offset==0);
	s.Observe(12,.2,111.9);
	assert(std::abs(s.Offset-100)<1e-6);
	s.Observe(13,1.1,112);
	assert(std::abs(s.Offset-100)<1e-6);
	assert(Fresh(.12,.4) && !Fresh(.751,.8) && !Fresh(.01,1.1));
	assert(Lead(.1,.001,2000,1)==0 && Lead(.1,.4,2000,1)==0);
	assert(Lead(.1,.1,9000,-1)==0 && Lead(.1,.1,15000,1)==0);
	assert(Lead(.5,.1,3000,1)==.08 && Lead(.5,.1,10000,1)==.04);
	// The same 10 Hz stream, 60 Hz display, and 14/s correction as the native ghost.
	// Measure only display error after receipt, excluding network transit.
	double oldX=0, newX=0, oldSum=0, newSum=0;
	constexpr double Speed=6000;
	for(int frame=0; frame<600; ++frame)
	{
		const double t=frame/60., age=(frame%6)/60.;
		const double sample=(t-age)*Speed;
		const double blend=1-std::exp(-14./60);
		oldX+=(sample-oldX)*blend;
		newX+=(sample+Speed*Lead(age,.1,Speed,1)-newX)*blend;
		oldSum+=std::abs(t*Speed-oldX);
		newSum+=std::abs(t*Speed-newX);
	}
	assert(newSum<.75*oldSum);
	std::printf("PASS simulated mean display error cm (60 m/s): hold %.1f, bounded lead %.1f\n",oldSum/600,newSum/600);
}
