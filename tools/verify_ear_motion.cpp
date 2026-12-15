// Exercise the production ear math with recorded installed HKX tracks.
#include "../src/ears_math.h"
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <stdexcept>
using namespace Canine::Ears::Math;
void Check(bool good, const char* message) { if (!good) throw std::runtime_error(message); }
int main(int argc,char** argv)
{
	try {
		Check(argc==2,"supply recorded track file");
		std::ifstream in(argv[1]); Check(in.good(),"cannot read tracks");
		std::string line; int count=0,moving=0,protectedPoses=0; float peak=0;
		while (std::getline(in,line)) {
			std::istringstream row(line); int side; Q dog,wolf;
			Check(bool(row>>side>>dog.x>>dog.y>>dog.z>>dog.w>>wolf.x>>wolf.y>>wolf.z>>wolf.w),"malformed frame");
			const auto relay=Relay(dog,wolf,side);
			const float angle=Angle(relay); peak=(std::max)(peak,angle);
			Check(std::isfinite(angle) && angle<=22*kRad+0.00001f,"ear exceeded upright envelope");
			const auto result=Mul(relay,wolf);
			Check(std::abs(result.x*result.x+result.y*result.y+result.z*result.z+result.w*result.w-1)<0.00001f,"non-unit output");
			if (Angle(Mul(wolf,Conj(kWolfNeutral[side])))>4*kRad) {
				Check(angle<0.0001f,"overrode a native wolf-ear pose"); ++protectedPoses;
			}
			if (angle>0.5f*kRad) ++moving;
			++count;
		}
		Check(count>1000 && moving>100 && protectedPoses>0,"insufficient recorded motion coverage");
		for (int side=0;side<2;++side)
			Check(Angle(Relay(kDogNeutral[side],kWolfNeutral[side],side))<0.0001f,"neutral ears displaced");
		for (int fps : {30,60,144}) {
			Listening state; const float dt=1.0f/fps;
			for(int i=0;i<fps;++i) state.Step(0,true,dt);
			Check(std::abs(state.Swivel(0))<0.00001f,"idle created ear twitching");
			for(int i=0;i<fps;++i) state.Step(-0.7f,true,dt);
			Check(state.Swivel(0)<state.Swivel(1) && state.Swivel(1)<0,"left turn has wrong leading ear");
			for(int i=0;i<fps*2;++i) state.Step(0.7f,true,dt);
			Check(state.Swivel(1)>state.Swivel(0) && state.Swivel(0)>0,"right turn has wrong leading ear");
			for(int i=0;i<fps*2;++i) state.Step(0.7f,false,dt);
			Check(std::abs(state.Swivel(0))+std::abs(state.Swivel(1))<0.00001f,"disabled tracking did not release ears");
			state.Step(-0.7f,true,1.0f);
			Check(!state.ready && state.Swivel(0)==0,"cull gap caused a kick");
		}
		std::cout<<"PASS: "<<count<<" recorded ear frames, "<<moving<<" reconnected frames, "<<protectedPoses
			<<" native-pose frames preserved; peak relay "<<peak/kRad<<" deg. Listening direction, release and cull reset passed at 30/60/144 FPS.\n";
	} catch(const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
}
