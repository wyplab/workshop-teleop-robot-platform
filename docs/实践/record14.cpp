#include "AVDEMuxer.h"
#include <QCoreApplication>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>
using namespace std::chrono;
void require(bool ok,const char* msg){ if(!ok) throw std::runtime_error(msg); }

// 只用于本章的无 B 帧、10 fps 样本。排空解码输出，再从 EOF 触发下一次请求。
void collect(AVContext& ac, uint64_t generation, int first, int last) {
    auto deadline=steady_clock::now()+seconds(8);
    int n=0;
    while(steady_clock::now()<deadline) {
        AVFramePtr frame;
        if(ac.seek_generation.load()==generation && ac.video_queue_.pop(frame)) {
            auto ms=av_rescale_q(frame->pts,ac.video_src_timebase,{1,1000});
            if(!n) std::cout<<"generation="<<generation<<" first_ms="<<ms<<std::endl;
            require(ms==first+100*n,"unexpected decoded PTS");
            ++n;
        } else if(ac.demux_eof.load() && n && first+100*(n-1)==last) {
            std::cout<<"frames="<<n<<" last_ms="<<last<<std::endl;
            return;
        } else std::this_thread::sleep_for(milliseconds(2));
    }
    throw std::runtime_error("timeout waiting for decoded frames");
}

int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    try {
        {
            AVContext ac;
            AVDEMuxer d(&ac);
            d.SetStreamCallBack([](bool ok){if(!ok) std::cerr<<"open idx failed\n";});
            require(d.Open("sample.idx"),"worker");
            collect(ac,0,0,5500);
            require(ac.segment_count==3 && ac.videoDuration==5.5,"index");
            d.Seek(3.65); collect(ac,1,3000,5500);
            d.Seek(4.0); collect(ac,2,4000,5500);
            d.Seek(-1); collect(ac,3,0,5500);
            d.Seek(99); collect(ac,4,5000,5500);
        }
        {
            AVContext ac;
            AVDEMuxer d(&ac);
            d.SetStreamCallBack([](bool ok){if(!ok) std::cerr<<"open segment failed\n";});
            require(d.StartRecording("copy.mp4") && d.Open("source.flv"),"record");
            collect(ac,0,0,1900);
        }
        {
            AVContext ac;
            AVDEMuxer d(&ac);
            d.SetStreamCallBack([](bool ok){if(!ok) std::cerr<<"open segment failed\n";});
            require(d.StartRecording("missing/copy.mp4") && d.Open("source.flv"),"request");
            collect(ac,0,0,1900);
            require(!d.IsRecording(),"output failure not cleared");
        }
        {
            AVContext ac;
            AVDEMuxer d(&ac);
            d.SetStreamCallBack([](bool ok){if(!ok) std::cerr<<"open idx failed\n";});
            require(d.StartRecording("across.flv") && d.Open("sample.idx"),"cross-record");
            collect(ac,0,0,5500);
        }
        std::cout<<"RECORD14 PASS"<<std::endl;
    } catch(const std::exception& e) {std::cerr<<e.what()<<std::endl; return 1;}
}
