#include "../../Game/Source/NeonApex/Public/ApexNetTiming.h"
#include <cassert>
#include <cstdio>

using namespace ApexNetTiming;
int main()
{
	assert(WaitMinutes(0)==1 && WaitMinutes(-5)==1 && WaitMinutes(std::nan(""))==1);
	assert(WaitMinutes(61)==2 && WaitMinutes(3600)==60 && WaitMinutes(1e12)==31*1440);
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
	// A quiet window must not hand the clock to one slow, one-sided trip.
	Sync w;
	for (int I = 0; I < 6; ++I) w.Observe(4.*I,.12,4.*I+50.-.06);
	assert(w.Settled() && std::abs(w.Offset-50.)<1e-6);
	w.Observe(24.,.9,24.+50.-.05); // all delay on the way up
	assert(std::abs(w.Offset-50.)<1e-6);
	for (int I = 0; I < 12; ++I) w.Observe(30.+4.*I,.2,30.+4.*I+50.02-.1);
	assert(std::abs(w.Offset-50.02)<1e-6); // real drift is followed once older trips expire
	// Stamped motion: whole-journey projection, bounded and safe at discontinuities.
	const Vec Go{4500.,0.,300.};
	Vec P = Project(Go,{},.2);
	assert(std::abs(P.X-900.)<1e-6 && P.Y==0. && std::abs(P.Z-60.)<1e-6);
	assert(Project(Go,{},5.).X==Project(Go,{},MaxLead).X && Project(Go,{},-1.).X==0.);
	assert(Project({4500.,0.,9000.},{},.3).Z==MaxClimb && Project({50.,0.,0.},{},.2).X==0. && Project({1e9,0.,0.},{},.2).X==0.);
	assert(Accel({0.,0.,0.},{4500.,0.,0.},.1).X==0.);          // reset, not acceleration
	assert(Accel({4500.,0.,0.},{4400.,0.,0.},.0).X==0. && Accel({4500.,0.,0.},{4400.,0.,0.},.9).X==0.);
	assert(std::abs(Accel({4500.,0.,0.},{4400.,100.,0.},.1).Y-1000.)<1e-6);
	// Braking from 5 m/s at 25 m/s2: at rest after 0.2 s and 50 cm, then still.
	const Vec Slow{500.,0.,0.}, Brake{-2500.,0.,0.};
	assert(std::abs(Project(Slow,Brake,.1).X-37.5)<1e-6 && std::abs(Carry(Slow,Brake,.1).X-250.)<1e-6);
	assert(std::abs(Project(Slow,Brake,.2).X-50.)<1e-6 && Carry(Slow,Brake,.2).X==0.);
	assert(std::abs(Project(Slow,Brake,.3).X-50.)<1e-6 && Carry(Slow,Brake,.3).X==0. && Carry(Slow,Brake,.3).Y==0.);
	for (double T = 0.; T < .5; T += .01)
	{
		assert(Carry(Slow,Brake,T).X >= 0. && Project(Slow,Brake,T+.01).X >= Project(Slow,Brake,T).X - 1e-9);
	}
	assert(Carry(Go,{},.1).X==4500. && Carry(Go,{},MaxLead).X==0. && Carry(Go,{},-.1).X==0.);
	assert(std::abs(YawRate(179.,-179.,.1)-20.)<1e-6 && YawRate(0.,170.,.1)==0. && YawRate(0.,5.,0.)==0.);
	assert(YawLead(100.,5.)==20. && std::abs(YawLead(-50.,.1)+5.)<1e-6);
	const double NaN = std::nan("");
	assert(Project({NaN,0.,0.},{},.2).X==0. && Carry({NaN,0.,0.},{},.2).X==0.);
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
