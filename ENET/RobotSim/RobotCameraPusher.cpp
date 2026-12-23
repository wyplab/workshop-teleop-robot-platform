#include "RobotCameraPusher.h"
#include "WorkshopRenderer.h"
#include "RtmpPublisher.h"
#include "../SigServer/define.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/opt.h>
}

RobotCameraPusher::RobotCameraPusher(int width, int height, int fps, SnapshotProvider provider, FrameProvider cameraFrame,
                                     std::shared_ptr<const WorkshopWorld> world)
    : width_(width)
    , height_(height)
    , fps_(fps)
    , provider_(std::move(provider))
    , camera_frame_(std::move(cameraFrame))
    , world_(std::move(world))
{
}

RobotCameraPusher::~RobotCameraPusher()
{
    Stop();
}

bool RobotCameraPusher::Start(const std::string& rtmpUrl)
{
    Stop();
    stop_.store(false);
    running_.store(true);
    stream_lost_.store(false);
    force_drop_.store(false);
    pushed_frames_.store(0);
    last_frame_sent_ms_.store(0);
    thread_.reset(new std::thread(&RobotCameraPusher::PushLoop, this, rtmpUrl));
    return true;
}

void RobotCameraPusher::Stop()
{
    stop_.store(true);
    if(thread_ && thread_->joinable())
    {
        thread_->join();
    }
    thread_.reset();
    running_.store(false);
}

bool RobotCameraPusher::StartLocalRecord(const std::string& filePath)
{
    if(filePath.empty())
    {
        return false;
    }
    std::lock_guard<std::mutex> lock(rec_mutex_);
    rec_target_path_ = filePath;
    rec_want_active_ = true;
    rec_frames_.store(0);
    return true;
}

void RobotCameraPusher::StopLocalRecord()
{
    std::lock_guard<std::mutex> lock(rec_mutex_);
    rec_want_active_ = false;
}

bool RobotCameraPusher::IsLocalRecording() const
{
    if(rec_active_.load())
    {
        return true;
    }
    std::lock_guard<std::mutex> lock(rec_mutex_);
    return rec_want_active_;
}

std::string RobotCameraPusher::LocalRecordPath() const
{
    std::lock_guard<std::mutex> lock(rec_mutex_);
    return rec_target_path_;
}

void RobotCameraPusher::PushLoop(std::string url)
{
    printf("[RobotCamera] 开始推流 -> %s (%dx%d@%dfps)\n",
           url.c_str(), width_, height_, fps_);

    EventLoop mediaLoop(1);
    auto publisher = RtmpPublisher::Create(&mediaLoop);
    AVCodecContext* codecCtx = nullptr;
    AVFrame* frame = nullptr;
    AVPacket* pkt = nullptr;


    // 机器人侧本地录像上下文（由信令 RECORD_CTRL 触发，免转码写盘）
    AVFormatContext* recFmtCtx = nullptr;
    AVStream* recStream = nullptr;
    std::string recOpenPath;
    bool recGotKeyFrame = false;
    int64_t recBasePts = AV_NOPTS_VALUE;
    int64_t recLastDts = AV_NOPTS_VALUE;

    auto closeLocalRec = [&]() {
        if(recFmtCtx)
        {
            if(recFmtCtx->pb && !(recFmtCtx->oformat->flags & AVFMT_NOFILE))
            {
                av_write_trailer(recFmtCtx);
                avio_closep(&recFmtCtx->pb);
            }
            avformat_free_context(recFmtCtx);
            recFmtCtx = nullptr;
            recStream = nullptr;
            rec_active_.store(false);
            printf("[RobotRecord] 停止本地录像 %s (frames=%llu)\n",
                   recOpenPath.c_str(),
                   static_cast<unsigned long long>(rec_frames_.load()));
            recOpenPath.clear();
        }
    };

    auto syncLocalRec = [&]() {
        bool want = false;
        std::string target;
        {
            std::lock_guard<std::mutex> lock(rec_mutex_);
            want = rec_want_active_;
            target = rec_target_path_;
        }
        if(want && !recFmtCtx && codecCtx)
        {
            if(avformat_alloc_output_context2(&recFmtCtx, nullptr, nullptr, target.c_str()) < 0 || !recFmtCtx)
            {
                printf("[RobotRecord] 打开录像容器失败: %s\n", target.c_str());
                std::lock_guard<std::mutex> lock(rec_mutex_);
                rec_want_active_ = false;
                return;
            }
            recStream = avformat_new_stream(recFmtCtx, nullptr);
            if(!recStream || avcodec_parameters_from_context(recStream->codecpar, codecCtx) < 0)
            {
                avformat_free_context(recFmtCtx);
                recFmtCtx = nullptr;
                recStream = nullptr;
                return;
            }
            recStream->codecpar->codec_tag = 0;
            recStream->time_base = codecCtx->time_base;
            if(!(recFmtCtx->oformat->flags & AVFMT_NOFILE))
            {
                if(avio_open(&recFmtCtx->pb, target.c_str(), AVIO_FLAG_WRITE) < 0)
                {
                    printf("[RobotRecord] avio_open 失败: %s\n", target.c_str());
                    avformat_free_context(recFmtCtx);
                    recFmtCtx = nullptr;
                    recStream = nullptr;
                    std::lock_guard<std::mutex> lock(rec_mutex_);
                    rec_want_active_ = false;
                    return;
                }
            }
            if(avformat_write_header(recFmtCtx, nullptr) < 0)
            {
                avio_closep(&recFmtCtx->pb);
                avformat_free_context(recFmtCtx);
                recFmtCtx = nullptr;
                recStream = nullptr;
                std::lock_guard<std::mutex> lock(rec_mutex_);
                rec_want_active_ = false;
                return;
            }
            recOpenPath = target;
            recGotKeyFrame = false;
            recBasePts = AV_NOPTS_VALUE;
            recLastDts = AV_NOPTS_VALUE;
            rec_frames_.store(0);
            rec_active_.store(true);
            printf("[RobotRecord] 开始本地录像 %s\n", recOpenPath.c_str());
        }
        else if(!want && recFmtCtx)
        {
            closeLocalRec();
        }
    };

    auto cleanup = [&]() {
        if (!stop_.load()) stream_lost_.store(true);
        closeLocalRec();
        publisher->Close();
        if(codecCtx) avcodec_free_context(&codecCtx);
        if(frame) av_frame_free(&frame);
        if(pkt) av_packet_free(&pkt);
        running_.store(false);
    };

    std::unique_ptr<WorkshopRenderer> workshop;
    if (world_) {
        try {
            workshop.reset(new WorkshopRenderer(width_, height_, *world_));
        } catch (const std::exception& e) {
            std::fprintf(stderr, "[RobotCamera] workshop renderer: %s\n", e.what());
            cleanup();
            return;
        }
    }

    const AVCodec* codec = avcodec_find_encoder_by_name("libx264");
    if(!codec)
    {
        codec = avcodec_find_encoder(AV_CODEC_ID_H264);
    }
    if(!codec)
    {
        printf("[RobotCamera] 未找到 H.264 编码器\n");
        cleanup();
        return;
    }

    codecCtx = avcodec_alloc_context3(codec);
    codecCtx->codec_id = AV_CODEC_ID_H264;
    codecCtx->codec_type = AVMEDIA_TYPE_VIDEO;
    codecCtx->width = width_;
    codecCtx->height = height_;
    codecCtx->pix_fmt = AV_PIX_FMT_YUV420P;
    codecCtx->time_base = AVRational{1, fps_};
    codecCtx->framerate = AVRational{fps_, 1};
    codecCtx->gop_size = fps_; // 25 fps 下每秒一个关键帧，限制中途订阅的起播等待
    codecCtx->max_b_frames = 0;
    codecCtx->bit_rate = 600000;

    codecCtx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

    AVDictionary* encOpts = nullptr;
    av_dict_set(&encOpts, "preset", "ultrafast", 0);
    av_dict_set(&encOpts, "tune", "zerolatency", 0);
    av_dict_set(&encOpts, "profile", "baseline", 0);

    int ret = avcodec_open2(codecCtx, codec, &encOpts);
    av_dict_free(&encOpts);
    if(ret < 0)
    {
        printf("[RobotCamera] avcodec_open2 失败 ret=%d\n", ret);
        cleanup();
        return;
    }

    MediaInfo info;
    info.audio_codec_id = 0;
    info.video_width = width_;
    info.video_height = height_;
    info.video_framerate = fps_;
    publisher->SetChunkSize(4096);
    if (!publisher->SetVideoParameterSets(codecCtx->extradata, codecCtx->extradata_size, info) ||
        publisher->OpenUrl(url, 1500) < 0) {
        std::fprintf(stderr, "[RobotCamera] RTMP configuration/connection failed\n");
        cleanup();
        return;
    }
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!stop_.load() && publisher->IsConnected() && !publisher->IsPublishing() &&
           std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    if (!publisher->IsPublishing() || stop_.load()) {
        std::fprintf(stderr, "[RobotCamera] RTMP publish negotiation did not complete\n");
        cleanup();
        return;
    }

    frame = av_frame_alloc();
    frame->format = codecCtx->pix_fmt;
    frame->width = width_;
    frame->height = height_;
    if(av_frame_get_buffer(frame, 32) < 0)
    {
        printf("[RobotCamera] av_frame_get_buffer 失败\n");
        cleanup();
        return;
    }

    pkt = av_packet_alloc();

    printf("[RobotCamera] RTMP 推流已建立 -> %s\n", url.c_str());

    const auto period = std::chrono::microseconds(1000000 / fps_);
    const auto startTime = std::chrono::steady_clock::now();
    auto nextTick = startTime;
    uint64_t frameIdx = 0;

    while(!stop_.load())
    {
        if(force_drop_.load())
        {
            printf("[RobotCamera] 模拟/检测到视频推流中断!\n");
            stream_lost_.store(true);
            break;
        }

        syncLocalRec();
        nextTick += period;

        if(av_frame_make_writable(frame) < 0)
        {
            break;
        }

        if (camera_frame_)
        {
            if (!camera_frame_(*frame))
            {
                // 没有新图像时让出编码线程，不重复发送上一帧。
                std::this_thread::sleep_until(nextTick);
                nextTick = std::chrono::steady_clock::now();
                continue;
            }
            const auto elapsed = std::chrono::steady_clock::now() - startTime;
            const auto us = std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count();
            frame->pts = std::max<int64_t>(frameIdx, av_rescale_q(us, AVRational{1, 1000000}, codecCtx->time_base));
            frameIdx = frame->pts;
        }
        else
        {
            workshop->Render(*frame, provider_());
            frame->pts = static_cast<int64_t>(frameIdx);
        }
        ++frameIdx;

        ret = avcodec_send_frame(codecCtx, frame);
        if(ret < 0)
        {
            printf("[RobotCamera] avcodec_send_frame 失败 ret=%d\n", ret);
            break;
        }

        bool writeErr = false;
        while(ret >= 0)
        {
            ret = avcodec_receive_packet(codecCtx, pkt);
            if(ret == AVERROR(EAGAIN) || ret == AVERROR_EOF)
            {
                break;
            }
            if(ret < 0)
            {
                writeErr = true;
                break;
            }

            // 同步免转码写入机器人侧本地录像（如果由 RECORD_CTRL 开启）
            if(recFmtCtx && recStream)
            {
                if(!recGotKeyFrame && (pkt->flags & AV_PKT_FLAG_KEY))
                {
                    recGotKeyFrame = true;
                    recBasePts = (pkt->dts != AV_NOPTS_VALUE) ? pkt->dts : pkt->pts;
                }
                if(recGotKeyFrame)
                {
                    AVPacket* rp = av_packet_alloc();
                    if(rp && av_packet_ref(rp, pkt) == 0)
                    {
                        int64_t dts = (rp->dts != AV_NOPTS_VALUE) ? rp->dts : rp->pts;
                        int64_t pts = (rp->pts != AV_NOPTS_VALUE) ? rp->pts : dts;
                        if(recBasePts != AV_NOPTS_VALUE)
                        {
                            dts = (dts >= recBasePts) ? (dts - recBasePts) : 0;
                            pts = (pts >= recBasePts) ? (pts - recBasePts) : 0;
                        }
                        if(recLastDts != AV_NOPTS_VALUE && dts <= recLastDts)
                        {
                            dts = recLastDts + 1;
                            if(pts < dts) pts = dts;
                        }
                        recLastDts = dts;
                        rp->dts = av_rescale_q(dts, codecCtx->time_base, recStream->time_base);
                        rp->pts = av_rescale_q(pts, codecCtx->time_base, recStream->time_base);
                        rp->duration = av_rescale_q(rp->duration, codecCtx->time_base, recStream->time_base);
                        rp->stream_index = recStream->index;
                        rp->pos = -1;
                        if(av_interleaved_write_frame(recFmtCtx, rp) >= 0)
                        {
                            rec_frames_.fetch_add(1);
                        }
                    }
                    if(rp) av_packet_free(&rp);
                }
            }

            const int64_t timestamp = av_rescale_q(pkt->dts, codecCtx->time_base, AVRational{1,1000});
            const int result = publisher->PushVideoFrame(pkt->data, pkt->size, timestamp);
            av_packet_unref(pkt);
            if (result < 0 || !publisher->IsPublishing()) {
                std::fprintf(stderr, "[RobotCamera] RTMP video send failed\n");
                if(!stop_.load()) stream_lost_.store(true);
                writeErr = true;
                break;
            }
            last_frame_sent_ms_.store(NowMillis());
            pushed_frames_.fetch_add(1);
        }

        if(writeErr)
        {
            break;
        }

        auto now = std::chrono::steady_clock::now();
        if(nextTick > now)
        {
            std::this_thread::sleep_until(nextTick);
        }
        else if((now - nextTick) > std::chrono::milliseconds(200))
        {
            nextTick = now;
        }
    }

    printf("[RobotCamera] 停止推流 (累计发送帧数=%llu)\n",
           static_cast<unsigned long long>(pushed_frames_.load()));
    cleanup();
}
