// Replays a recorded drive through recorded packet timings and the game's own
// prediction header. Both models see identical packets and frames.
//   net_replay drive.csv timings.tsv [hz]
// drive.csv: -ApexDriveCsv output. timings.tsv: sent, room, received in ms.
// Error is distance from where the rival really was at the displayed instant.
#include "../../Game/Source/NeonApex/Public/ApexNetTiming.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>
using namespace ApexNetTiming;
struct Pose { double t; Vec p; double yaw; int segment; };
struct Packet { double sent, room, got; };
static double Dist(const Vec& a,const Vec& b){return std::sqrt((a.X-b.X)*(a.X-b.X)+(a.Y-b.Y)*(a.Y-b.Y)+(a.Z-b.Z)*(a.Z-b.Z));}
static std::vector<Pose> Drive(const char* path)
{
	std::ifstream in(path); std::string line,cell; std::getline(in,line);
	std::map<std::string,int> col; { std::stringstream s(line); for(int i=0;std::getline(s,cell,',');i++)col[cell]=i; }
	std::vector<Pose> out; std::string last; int seg=0;
	while(std::getline(in,line)){
		std::vector<std::string> f; std::stringstream s(line); while(std::getline(s,cell,','))f.push_back(cell);
		if(int(f.size())<=col["z"])continue;
		const auto n=[&](const char* k){return std::atof(f[col[k]].c_str());};
		Pose q{n("t"),{n("x"),n("y"),n("z")},n("heading"),seg};
		// The test script teleports between cases. Never score across one.
		if(!out.empty()&&Dist(q.p,out.back().p)>9000.*std::max(.02,q.t-out.back().t)+200.)q.segment=++seg;
		if(out.empty()||q.t>out.back().t)out.push_back(q);
	}
	return out;
}
static bool At(const std::vector<Pose>& d,double t,Pose& out,Vec* v=nullptr)
{
	auto it=std::lower_bound(d.begin(),d.end(),t,[](const Pose& a,double b){return a.t<b;});
	if(it==d.begin()||it==d.end())return false;
	const Pose &a=it[-1],&b=*it; const double w=(t-a.t)/(b.t-a.t),dt=b.t-a.t;
	if(a.segment!=b.segment)return false;
	out=a; out.t=t; out.p={a.p.X+(b.p.X-a.p.X)*w,a.p.Y+(b.p.Y-a.p.Y)*w,a.p.Z+(b.p.Z-a.p.Z)*w};
	if(v)*v={(b.p.X-a.p.X)/dt,(b.p.Y-a.p.Y)/dt,(b.p.Z-a.p.Z)/dt};
	return true;
}
static double Pct(std::vector<double> a,double p){std::sort(a.begin(),a.end());return a[std::max<size_t>(1,size_t(std::ceil(p*a.size())))-1];}
int main(int argc,char** argv)
{
	assert(argc>=3);
	const auto drive=Drive(argv[1]); const double hz=argc>3?std::atof(argv[3]):60.;
	std::vector<Packet> net; { std::ifstream in(argv[2]); Packet p; while(in>>p.sent>>p.room>>p.got)net.push_back({p.sent/1000,p.room/1000,p.got/1000}); }
	assert(!drive.empty()&&net.size()>20);
	const double lap=net.back().sent-net.front().sent+.1, begin=drive.front().t, end=drive.back().t;
	std::printf("model,frames,err_cm_p50,p95,p99,behind_ms_p50,p95,p99,jerk_cm_p50,p95,p99\n");
	for(int model=0;model<3;model++){
		std::vector<double> err,behind,jerk; size_t next=0; int loop=0;
		struct { Pose p; double at=0,room=0,got=0,step=0; Vec v,a; bool ok=false; } s; Vec shown{},prevMove{}; bool visible=false; int runway=0,seg=-1;
		for(double t=begin;t<end;t+=1/hz){
			for(;;){
				const Packet& k=net[next]; const double base=begin+loop*lap-net.front().sent;
				if(k.got+base>t)break;
				Pose q; Vec v; const double sent=k.sent+base,room=k.room+base;
				if(At(drive,sent,q,&v)){
					if(q.segment!=seg){s.ok=false;visible=false;runway=0;seg=q.segment;}
					if(model<2){ s.step=PredictionStep(s.ok,room-s.room,k.got+base-s.got);
						s.v=s.step>0?Vec{(q.p.X-s.p.p.X)/s.step,(q.p.Y-s.p.p.Y)/s.step,0}:Vec{}; }
					else { s.a=s.ok?Accel(s.v,v,sent-s.at):Vec{}; s.v=v; }
					s.p=q;s.at=sent;s.room=room;s.got=k.got+base;s.ok=true;
				}
				if(++next==net.size()){next=0;loop++;}
			}
			Pose truth; Vec tv; if(!s.ok||!At(drive,t,truth,&tv)||truth.segment!=seg){visible=false;continue;}
			if(!Fresh(t-s.got,t-s.room)){visible=false;continue;}
			Vec goal=s.p.p; Vec before=shown;
			if(model<2){ const double sp=std::hypot(s.v.X,s.v.Y),l=model?Lead(t-s.got,s.step,sp,1.):0.; goal.X+=s.v.X*l; goal.Y+=s.v.Y*l; }
			else { const Vec o=Project(s.v,s.a,t-s.at); goal={goal.X+o.X,goal.Y+o.Y,goal.Z+o.Z};
				if(visible){const Vec c=Carry(s.v,s.a,t-s.at); shown={shown.X+c.X/hz,shown.Y+c.Y/hz,shown.Z+c.Z/hz};} }
			const double e=Dist(goal,shown); const double b=(!visible||e>4000)?1.:model<2?BlendAlpha(e,1/hz):SettleAlpha(e,1/hz);
			shown={shown.X+(goal.X-shown.X)*b,shown.Y+(goal.Y-shown.Y)*b,shown.Z+(goal.Z-shown.Z)*b};
			if(!visible){visible=true;runway=0;prevMove={};continue;}
			const Vec move{shown.X-before.X,shown.Y-before.Y,shown.Z-before.Z};
			if(++runway>hz/2){
				const double sp=std::hypot(tv.X,tv.Y);
				err.push_back(Dist(shown,truth.p));
				if(sp>1000)behind.push_back(((truth.p.X-shown.X)*tv.X+(truth.p.Y-shown.Y)*tv.Y)/(sp*sp)*1000);
				jerk.push_back(Dist(move,prevMove));
			}
			prevMove=move;
		}
		std::printf("%s,%zu",model==0?"hold":model==1?"receipt_lead":"stamped",err.size());
		for(const auto* a:{&err,&behind,&jerk})for(double p:{.5,.95,.99})std::printf(",%.0f",Pct(*a,p));
		std::puts("");
	}
}
