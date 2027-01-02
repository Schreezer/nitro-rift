// Standalone iOS control regression tests. No Unreal or phone needed.
#include "../../Game/Source/NeonApex/Private/ApexMobileDrive.h"
#include <cassert>
#include <cstdio>

using namespace ApexMobile;
using C = Control;

static void test_safe_area(float width, float height, float sides, float bottom, bool tilt)
{
	const Layout l{width-2*sides, height-bottom, tilt};
	const float u=l.Unit();
	const C pads[]={C::Left,C::Right,C::Brake,C::Drift,C::Nitro,C::Pause,C::Camera};
	for (C c:pads)
	{
		if (tilt && (c==C::Left || c==C::Right)) { continue; }
		const auto p=l.Place(c);
		// Touch diameter at least 44 points, including the small utility icons.
		for(int i=0;i<360;i+=3)
		{
			const float angle=i*.01745329252f;
			const float r=std::max(p.Radius,22.f);
			const float x=p.X+r*std::cos(angle),y=p.Y+r*std::sin(angle);
			assert(x>=0 && x<l.W && y>=0 && y<l.H && l.Hit(x,y)==c);
		}
		for(C b:pads)
		{
			if(b==c || (tilt && (b==C::Left || b==C::Right))) { continue; }
			const auto other=l.Place(b);
			assert(std::hypot(p.X-other.X,p.Y-other.Y) > p.Radius+other.Radius+.028f*u);
		}
	}
	assert(l.Hit(.5f*l.W,l.H-.087f*u)==C::None);
	if (tilt)
	{
		assert(l.Hit(.02f*u,l.H-1)==C::Drift);
		assert(l.Hit(.45f*u,l.H-1)==C::Brake);
		assert(l.Hit(l.W-1,l.H-1)==C::Nitro);
		return;
	}
	const auto brake=l.Place(C::Brake), nitro=l.Place(C::Nitro);
	const float dist=std::hypot(brake.X-nitro.X,brake.Y-nitro.Y);
	assert(dist-brake.Radius-nitro.Radius>10.f);
	const float gutter=(dist+brake.Radius-nitro.Radius)/(2.f*dist);
	assert(l.Hit(brake.X+gutter*(nitro.X-brake.X),brake.Y+gutter*(nitro.Y-brake.Y))==C::None);

	Deck fingers;
	bool launch=false;
	auto read=[&](){return fingers.Drive({},true,false,0,launch);};
	assert(fingers.Begin(0,l.Hit(.30f*u,l.H-1)));
	assert(read().Steer==0);
	fingers.Move(0,l.SteeringAt(-10));
	assert(read().Steer==-1);
	assert(fingers.Begin(1,C::Drift) && fingers.Begin(2,C::Nitro));
	const auto roll=read();
	assert(roll.Drift && roll.Nitro && roll.Steer==-1);
	fingers.Move(0,l.SteeringAt(.44f*u));
	assert(read().Steer==1);
	assert(fingers.Begin(3,C::Left));
	fingers.Move(0,l.SteeringAt(.301f*u));
	assert(read().Steer==-1);
	fingers.End(3,C::None,true);
	assert(read().Steer==0);
	fingers.Move(0,l.SteeringAt(-1));
	assert(read().Steer==-1);
	fingers.Clear();
	for(int i=0;i<4;++i) { fingers.End(i,C::Pause); }
	const auto resumed=read();
	assert(!resumed.Nitro && !resumed.Drift && resumed.Steer==0 && !fingers.Buttons.Consume(C::Pause));
}

int main()
{
	// Aeon's 1912 pixel viewport and 1664 pixel Canvas. The START legend
	// was centred at x=832 while its artwork was at x=956.
	constexpr HudAxis x{124,1664,1912}, y{0,838,880};
	static_assert(x.Leading(124)==0 && x.Trailing(124)==0 && x.Origin+x.Clip/2==956);
	static_assert(y.Leading(0)==0 && y.Trailing(42)==0);
	constexpr HudAxis full{0,1912,1912}, partial{64,1800,1912};
	static_assert(full.Leading(124)==124 && full.Trailing(124)==124);
	static_assert(partial.Leading(124)==60 && partial.Trailing(124)==76);
	static_assert(full.Leading(0)==0 && full.Trailing(0)==0);
	for(bool tilt:{true,false})
	{
		test_safe_area(568,320,0,0,tilt);
		test_safe_area(667,375,0,0,tilt);
		test_safe_area(812,375,44,21,tilt);
		test_safe_area(852,393,59,21,tilt);
		test_safe_area(956,440,62,21,tilt);
		test_safe_area(1194,834,0,20,tilt);
	}
	MotionLayout mode;
	assert(mode.Update(true,true,.016f,false));
	assert(mode.Update(true,false,.1f,false));
	assert(mode.Update(true,false,.45f,true));
	assert(!mode.Update(true,false,.01f,false));
	assert(!mode.Update(true,true,.01f,true));
	assert(mode.Update(true,true,.01f,false));
	assert(!mode.Update(false,true,.01f,false));
	// Shared hit and render geometry in the safe area at iPhone and iPad proportions.
	for (float w : {568.f, 667.f, 812.f, 956.f, 1194.f})
	for (float h : {320.f, 375.f, 440.f, 834.f})
	for (bool tilt : {false, true})
	{
		Layout l{w,h,tilt};
		for (C c : {C::Left,C::Right,C::Brake,C::Nitro,C::Drift,C::Camera,C::Pause})
		{
			if (tilt && (c==C::Left || c==C::Right)) { continue; }
			const auto p=l.Place(c);
			assert(l.Hit(p.X,p.Y)==c);
			assert(p.X>=p.Radius && p.X+p.Radius<=w && p.Y>=p.Radius && p.Y+p.Radius<=h);
			for (C b : {C::Left,C::Right,C::Brake,C::Nitro,C::Drift,C::Camera,C::Pause})
			{
				if (c==b || (tilt && (b==C::Left || b==C::Right))) { continue; }
				const auto other=l.Place(b);
				assert(std::hypot(p.X-other.X,p.Y-other.Y)>=p.Radius+other.Radius);
			}
		}
		assert(l.Hit(w*.5f,h*.5f)==Layout::None);
	}
	Deck d;
	bool launch = false;
	const auto race=[&]() { return d.Drive({},true,false,0,launch); };
	assert(d.Drive({},true,true,0,launch).Throttle==0 && !launch);
	assert(race().Throttle==1 && !launch);
	assert(d.Drive({},false,false,0,launch).Throttle==0);
	d.Begin(7,C::Nitro);
	d.End(7,Layout::None,true);
	assert(!race().Nitro);
	d.Begin(7,C::Drift);
	d.Begin(8,C::Brake);
	auto stop=race();
	assert(stop.Brake==1 && stop.Throttle==0 && stop.Drift);
	d.Clear();
	assert(d.Begin(1,C::Left) && d.Begin(2,C::Drift));
	assert(d.Begin(3,C::Right));
	assert(race().Steer==1 && race().Drift);
	d.End(3,C::Right);
	assert(race().Steer==-1 && race().Drift);
	d.Move(2,C::Right);
	assert(race().Steer==-1);
	d.Move(1,Layout::None);
	assert(race().Steer==0);
	d.Move(1,C::Right);
	assert(race().Steer==1 && race().Drift);
	d.End(1,Layout::None);
	assert(race().Steer==0 && race().Drift);
	d.Clear();
	assert(!race().Drift);
	// Auto throttle by itself must never look like an actual launch press.
	for (int i=0;i<30;++i)
	{
		auto out=d.Drive({},true,i<15,0,launch,true);
		assert(!launch && !out.Nitro);
	}
	d.Begin(4,C::Start);
	d.Drive({},true,true,0,launch,false);
	assert(!launch); // held too early
	d.Drive({},true,true,0,launch,true);
	assert(!launch);
	d.End(4,C::Start);
	d.Begin(4,C::Start);
	d.End(4,C::Start);
	for (int i=0;i<4;++i) { assert(!d.Drive({},true,true,0,launch,true).Nitro && launch); }
	int rewards=0;
	for (int i=0;i<10;++i)
	{
		const auto go=d.Drive({},true,false,0,launch,true);
		assert(go.Throttle==1 && !go.Nitro);
		rewards+=launch;
	}
	assert(rewards==1);
	d.Begin(4,C::Start);
	d.Clear();
	assert(!d.Drive({},true,false,0,launch,true).Nitro && !launch);
	d.Begin(4,C::Start);
	assert(d.Lit(C::Nitro,true,false));
	assert(!d.Drive({},true,false,0,launch,true).Nitro && launch);
	assert(!d.Lit(C::Nitro,false,false));
	assert(!race().Nitro && !launch);
	d.End(4,C::Nitro);
	assert(!race().Nitro);
	d.Begin(5,C::Brake);
	d.Begin(6,C::Nitro);
	auto braked=race();
	assert(!d.Lit(C::Nitro,false,d.Buttons.NitroBlocked));
	assert(braked.Brake==1 && braked.Throttle==0 && !braked.Nitro && !launch);
	d.End(5,C::Brake);
	assert(!race().Nitro);
	d.End(6,C::Nitro);
	assert(!race().Nitro);
	d.Begin(6,C::Nitro);
	d.End(6,C::Nitro);
	assert(race().Nitro && !race().Nitro);
	d.Begin(2,C::Camera);
	d.End(2,Layout::None);
	assert(!d.Buttons.Consume(C::Camera));
	assert(!d.Begin(3,C::Reset));
	d.Begin(3,C::Camera);
	d.End(3,C::Camera);
	assert(d.Buttons.Consume(C::Camera) && !d.Buttons.Consume(C::Camera));
	d.Begin(3,C::Pause);
	d.Clear();
	d.End(3,C::Pause);
	assert(!d.Buttons.Consume(C::Pause));
	assert(TiltAxis(0,0,0,1)==0 && TiltAxis(.03f,1,0,1)==0);
	assert(TiltAxis(1,0,0,1)==1 && TiltAxis(-1,0,0,1)==-1);
	assert(TiltAxis(.2f,1,0,1)==-TiltAxis(-.2f,1,0,1));
	assert(TiltAxis(.2f,1,0,0)<TiltAxis(.2f,1,0,1) && TiltAxis(.2f,1,0,1)<TiltAxis(.2f,1,0,2));
	assert(d.Drive({},true,false,.7f,launch).Steer==.7f);
	for (int level=0;level<3;++level)
	{
		float last=0;
		for (int i=0;i<=900;++i)
		{
			const float a=i*3.14159265f/1800;
			const float t=TiltAxis(std::sin(a),0.f,-std::cos(a),level);
			assert(t>=last && t<=1.f);
			assert(std::abs(t+TiltAxis(-std::sin(a),-std::cos(a),0.f,level))<.00001f);
			last=t;
		}
	}
	assert(TiltAxis(NAN,1,0,1)==0.f);
	assert(d.Drive({.3f,0,-.5f},false,false,.7f,launch).Steer==-.5f);
	std::puts("PASS control geometry, gestures, launch timing, tilt, pad, cancellation and braking");
}
