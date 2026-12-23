// 仅在新建的空实验目录中运行。合成 YUV 输入，不连接设备或信令。
#include "RobotCameraPusher.h"
extern "C" {
#include <libavutil/frame.h>
}
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>
#include <unistd.h>
int main(){
    if(access("robot.flv",F_OK)==0) return 2;
    int n=0;
    RobotCameraPusher cam(320,180,10,{},[&](AVFrame& f){
        if(n==3) cam.StartLocalRecord("robot.flv");
        if(n==23) cam.StopLocalRecord();
        for(int plane=0;plane<3;plane++)
            for(int y=0;y<(plane?90:180);y++)
                std::memset(f.data[plane]+y*f.linesize[plane],plane?128:40+n%120,plane?160:320);
        ++n;
        return true;
    },nullptr);
    if(!cam.Start("rtmp://127.0.0.1:29615/live/robot14")) return 3;
    for(int i=0;i<400 && cam.PushedFrames()<26;i++)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    cam.Stop();
    std::printf("pushed=%llu saved=%llu\n",(unsigned long long)cam.PushedFrames(),
                (unsigned long long)cam.LocalRecordFrames());
    return cam.PushedFrames()>=26 && cam.LocalRecordFrames()>0 ? 0 : 1;
}
