// Qt Core 控制台实验。真实读包、解码、转换，另以受控输入驱动 videoPlay 的直播分支。
#include "AVDEMuxer.h"
#include "H264_Decoder.h"
#include <QCoreApplication>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vector>
using namespace std::chrono;
void check(bool ok,const char* what) { if(!ok) throw std::runtime_error(what); }

void decode(const char* path,bool audio,bool missing=false,bool live=false) {
    std::cout<<"opening "<<path<<std::endl;
    AVContext ac;
    std::atomic<int> ready{0};
    AVDEMuxer demux(&ac);
    demux.SetStreamCallBack([&](bool ok){ready.store(ok?1:-1);});
    check(demux.Open(path),"worker");
    auto end=steady_clock::now()+seconds(6);
    const size_t expected=live?8:25;
    std::vector<int64_t> pts;
    int pcm=0;
    while(steady_clock::now()<end) {
        if(ready.load()==-1) break;
        AVFramePtr f;
        while(ac.video_queue_.pop(f)) {
            check(f && f->data[0] && f->data[1] && f->data[2] &&
                  f->format==AV_PIX_FMT_YUV420P && f->width==320 && f->height==180,"video");
            pts.push_back(av_rescale_q(f->pts,ac.video_src_timebase,{1,1000}));
        }
        while(ac.audio_queue_.pop(f)) {
            check(f && f->data[0] && f->sample_rate==44100 && f->channels==2 &&
                  f->format==AV_SAMPLE_FMT_S16 && f->nb_samples>0,"PCM");
            pcm+=f->nb_samples;
        }
        if(ac.demux_eof && pts.size()==expected && (!audio || pcm>0) &&
           (!live || ac.live_stream_ended)) break;
        std::this_thread::sleep_for(milliseconds(2));
    }
    if(missing) {
        check(ready==-1,"expected open failure");
        std::cout<<"missing: Open=true callback=false\n";
        return;
    }
    // 只检查是否已观察到 PCM，不以读线程 EOF 推断音频尾部已经排空。
    check(ready==1 && ac.demux_eof && pts.size()==expected && (pcm>0)==audio,"media counts");
    check(ac.is_live_stream==live && ac.live_stream_ended==live,"live state");
    for(size_t i=1;i<pts.size();i++) check(pts[i]-pts[i-1]==40,"PTS step");
    std::cout<<(live?"HTTP ended":path)<<" frames="<<pts.size()<<" tb="<<ac.video_src_timebase.num<<"/"
             <<ac.video_src_timebase.den<<" first/last_ms="<<pts.front()<<"/"<<pts.back()
             <<" PCM_seen="<<(pcm>0)<<"\n";
}

// 以下仅替换外部时钟、GUI 和宿主成员。videoPlay 函数体由配套脚本从工作区取出。
struct SigConnection {
    static inline int64_t now=1000;
    static int64_t SteadyNowMs(){ return now; }
};
struct Probe {
    AVContext context;
    AVContext* avContext_=&context;
    bool avDEMuxer_=true,stop_=false;
    std::atomic<bool> playback_paused_{false}, video_ever_received_{false};
    std::atomic<double> playback_speed_{1.0};
    std::atomic<int> sim_render_lag_ms_{0};
    std::atomic<int64_t> last_video_frame_ms_{0},live_lag_ms_x10_{0};
    std::atomic<uint64_t> live_dropped_frames_{0};
    std::mutex hud_mutex_,frameMutex_;
    struct {double playback_pos_sec=0;} hud_;
    AVFramePtr pendingFrame_;
    int64_t elapsed;
    std::vector<int64_t> input;
    int signalsSeen=0;
    void put(int64_t pts) {
        AVFramePtr p(av_frame_alloc(),[](AVFrame* f){av_frame_free(&f);});
        p->pts=pts;
        context.video_queue_.push(p);
    }
    void sig_repaint() {
        if(++signalsSeen==1) {
            check(pendingFrame_->pts==0,"anchor");
            pendingFrame_.reset();
            SigConnection::now+=elapsed;
            for(auto pts:input) put(pts);
        } else stop_=true;
    }
    void videoPlay();
};
#include "video12.inc"

void tick(const char* name,int64_t elapsed,std::vector<int64_t> input,int64_t selected,
          int64_t lag,int drops,int remain) {
    Probe p;
    p.elapsed=elapsed; p.input=input;
    SigConnection::now=1000;
    p.put(0);
    p.videoPlay();
    check(p.pendingFrame_ && p.pendingFrame_->pts==selected &&
          p.live_lag_ms_x10_==lag*10 && p.live_dropped_frames_==drops &&
          p.context.video_queue_.size()==remain,"videoPlay");
    std::cout<<name<<" lag="<<lag<<" dropped="<<drops<<" left="<<remain<<"\n";
}

int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    try {
        decode("video.flv",false);
        decode("av.flv",true);
        decode("absent.flv",false,true);
        check(argc==2,"local HTTP sample missing");
        decode(argv[1],false,false,true);
        tick("equal150",190,{40,80},40,150,0,1);
        tick("above150",191,{40,80},80,111,1,0);
        tick("queue3",40,{40,80,120,160},160,0,3,0);
        tick("noNewer",240,{40},40,190,0,0);
        tick("stillLate",400,{40,80},80,0,1,0);
        tick("noPTS",200,{AV_NOPTS_VALUE,80,120,160},AV_NOPTS_VALUE,0,0,3);
        tick("jump",10041,{40},40,0,0,0);
        std::cout<<"PLAYER12 PASS\n";
    } catch(const std::exception& e) { std::cerr<<e.what()<<"\n"; return 1; }
}
