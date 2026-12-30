// Deterministic replay at 45 m/s. RTT, payload delivery, pose age, bounded
// prediction and frame-to-frame smoothing are distinct measurements.
#include "../../Game/Source/NeonApex/Public/ApexNetTiming.h"
#include <cassert>
#include <cstdio>
#include <vector>
#include <cmath>
using namespace ApexNetTiming;
using Samples = std::vector<double>;
static double percentile(Samples a,double p)
{
	assert(!a.empty());
	std::sort(a.begin(),a.end());
	return a[static_cast<size_t>(std::ceil(p*a.size()))-1];
}
static void report(const Samples& a)
{
	std::printf(",%.1f,%.1f,%.1f",percentile(a,.5),percentile(a,.95),percentile(a,1));
}
struct Frame { int seq; double sent,room,delivered; };
struct Scenario { const char* name; double leg; int fps; bool jitter=false,loss=false,burst=false; };
static Samples simulate(Scenario profile,bool candidate)
{
	constexpr double Speed=4500.;
	const double dt=1./profile.fps;
	std::vector<Frame> stream;
	double upstream=0.,downstream=0.;
	Samples ping,delivery,age,lead,smoothing,display,movement;
	for(int i=0;i<600;i++){
		const double t=i*.1;
		const double u=profile.leg+(profile.jitter?((i*97)%111)*.001:0.);
		const double d=profile.leg+(profile.jitter?((i*67)%149)*.001:0.);
		// Serialized arrivals. A stalled link drains in batches without reordering.
		upstream=std::max(upstream,t+u);
		downstream=std::max(downstream,upstream+d);
		if(profile.burst && i%100>=30 && i%100<41)
			downstream=std::max(downstream,(i-i%100+41)*.1+d);
		if(i%10==0)ping.push_back(1000*(downstream-t));
		if(profile.loss&&i%5==2)continue; // omit application samples, not TCP segments
		stream.push_back({i,t,upstream,downstream});
		delivery.push_back((downstream-t)*1000.);
	}
	size_t next=0;
	Frame f{-1,0.,0.,0.};
	double step=0.,velocity=0.,x=0.,received=0.;
	bool visible=false;
	int hidden=0;
	for(int k=0;k<60*profile.fps;k++){
		const double t=k*dt;
		while(next<stream.size()&&stream[next].delivered<=t){
			const auto cur=stream[next++];
			step=PredictionStep(f.seq>=0&&cur.seq==f.seq+1,cur.room-f.room,t-received);
			velocity=step>0?Speed*(cur.sent-f.sent)/step:0.;
			f=cur; received=t;
		}
		if(f.seq<0)continue;
		if(!Fresh(t-received,t-f.room)){visible=false;hidden++;continue;}
		const double ahead=Lead(t-received,step,velocity,1.)*velocity;
		assert(ahead<=400.001);
		const double goal=f.sent*Speed+ahead;
		const double error=std::abs(goal-x);
		const bool snap=!visible||error>4000.;
		const double before=x;
		const double alpha=candidate?BlendAlpha(error,dt):1.-std::exp(-14.*dt);
		x=snap?goal:x+(goal-x)*alpha;
		visible=true;
		if(t<1.)continue;
		age.push_back((t-f.sent)*1000.);
		lead.push_back(ahead/Speed*1000.);
		smoothing.push_back((goal-x)/Speed*1000.);
		display.push_back((t-x/Speed)*1000.);
		if(!snap)movement.push_back(std::abs(x-before));
	}
	std::printf("%s,%s,%d,%d",profile.name,candidate?"new":"base",profile.fps,hidden);
	for(const Samples* samples:{&ping,&delivery,&age,&lead,&smoothing,&display,&movement})report(*samples);
	std::puts("");
	return display;
}
static void checkRecovery()
{
	Probes probes;
	double trip = 0.;
	probes.Sent(1, 0.); probes.Sent(2, 1.);
	assert(probes.Reply(1,1.2,trip) && std::abs(trip-1.2)<1e-6);
	assert(!probes.Reply(1,1.4,trip)); // duplicate
	assert(probes.Reply(2,2.2,trip));
	probes.Sent(3,3.); probes.Sent(4,4.);
	assert(probes.Reply(4,4.1,trip) && !probes.Reply(3,4.2,trip));
	probes.Sent(5,5.); probes.Sent(9,9.);
	assert(!probes.Reply(5,9.2,trip)); // bounded history
	probes = {};
	assert(!probes.Reply(9,9.3,trip) && !probes.Reply(-1,9.3,trip));
	assert(ShowGrid(true,false,0.) && ShowGrid(true,false,.588));
	assert(!ShowGrid(true,false,.75) && !ShowGrid(false,false,.1) && !ShowGrid(true,true,.1));
}
// A tight bend, hard stop and warp. Measure the filter alone, independent
// of the loss model, and ensure corrections never overshoot their target.
static double maneuver(int hz,bool adaptive)
{
	double x=0.,y=0.,sum=0.;
	for(int i=0;i<4*hz;i++){
		const double t=std::min(2.,double(i)/hz);
		const double gx=3000.*std::sin(t*1.5)+(i>=3*hz?8000.:0.);
		const double gy=3000.*(1.-std::cos(t*1.5));
		const double error=std::hypot(gx-x,gy-y);
		const double a=error>4000.?1.:(adaptive?BlendAlpha(error,1./hz):1.-std::exp(-14./hz));
		assert(a>0.&&a<=1.);
		x+=a*(gx-x); y+=a*(gy-y);
		const double residual=std::hypot(gx-x,gy-y);
		assert(residual<=error+.0001);
		if(i==3*hz-1) assert(residual<.01);
		if(i==3*hz) assert(residual==0.);
		sum+=residual;
	}
	return sum;
}
int main()
{
	checkRecovery();
	for(const int hz:{18,30,60,120})assert(maneuver(hz,true)<maneuver(hz,false));
	std::printf("scenario,model,hz,hidden_frames");
	for(auto key:{"model_rtt_ms","delivery_ms","raw_age_ms","lead_ms","blend_ms","display_age_ms","move_cm"})
		std::printf(",%s_p50,%s_p95,%s_max",key,key,key);
	std::puts("");
	for(const Scenario profile: {Scenario{"good",.02,60},{"high",.15,60},{"jitter",.05,60,true},
		{"loss",.05,60,false,true},{"burst",.04,60,false,false,true},{"slow",.04,18},
		{"mixed",.06,30,true,true,true}}){
		const auto base=simulate(profile,false);
		const auto after=simulate(profile,true);
		assert(after.size()==base.size());
		assert(percentile(after,.5)<=percentile(base,.5)+.001);
		assert(percentile(after,.95)<=percentile(base,.95)+.001);
	}
}
