#ifndef AV_COMMOEN_H
#define AV_COMMOEN_H
#include <QtGlobal>
#include <QDebug>
#include <atomic>
#include <memory>
#include <mutex>
#include "AV_Queue.h"
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include "libavutil/error.h"
}

using AVPacketPtr = std::shared_ptr<AVPacket>;
using AVFramePtr  = std::shared_ptr<AVFrame>;

typedef struct VIDEOCONFIG
{
    quint32 width;
    quint32 height;
    quint32 bitrate;
    quint32 framerate;
    quint32 gop;
    AVPixelFormat format;
}VideoConfig;

typedef struct AUDIOCONFIG
{
    quint32 channels;
    quint32 samplerate;
    quint32 bitrate;
    AVSampleFormat format;
}AudioConfig;

struct AVConfig
{
    VideoConfig video;
    AudioConfig audio;
};

struct AVContext
{
public:
    //音频相关参数//
    int32_t audio_sample_rate = 0;
    int32_t audio_channels_layout = 0;
    AVRational audio_src_timebase = {1, 1000};
    AVRational audio_dst_timebase = {1, 1000};
    AVSampleFormat audio_fmt = AV_SAMPLE_FMT_NONE;
    double audioDuration = 0.0;
    AVQueue<AVFramePtr> audio_queue_;
    //视频相关参数
    int32_t video_width = 0;
    int32_t video_height = 0;
    AVRational video_src_timebase = {1, 1000};
    AVRational video_dst_timebase = {1, 1000};
    AVPixelFormat video_fmt = AV_PIX_FMT_NONE;
    double videoDuration = 0.0;
    AVQueue<AVFramePtr> video_queue_;

    std::atomic<bool> is_live_stream{true};
    std::atomic<bool> demux_eof{false};
    std::atomic<bool> live_stream_ended{false};
    std::atomic<uint64_t> seek_generation{0};
    std::atomic<int> segment_count{0};
    std::atomic<int> current_segment{0};
    int avMediatype_ = 0;
};


class EncodBase
{
public:
    EncodBase():is_initialzed_(false),codec_(nullptr),codecContext_(nullptr){config_ = {};}
    virtual ~EncodBase(){if(codecContext_)avcodec_free_context(&codecContext_);}
    EncodBase(const EncodBase&) = delete;
    EncodBase& operator=(const EncodBase&) = delete;
public:
    virtual bool Open(AVConfig& config) = 0;
    virtual void Close() = 0;
    AVCodecContext* GetAVCodecContext() const
    {return codecContext_;}
protected:
    bool is_initialzed_ = false;
    AVConfig config_;
    AVCodec* codec_;
    AVCodecContext *codecContext_ = nullptr;
};

class DecodBase
{
public:
    DecodBase():is_initial_(false),video_index_(-1),audio_index_(-1),codec_(nullptr),codecCtx_(nullptr){config_ = {};}
    virtual ~DecodBase(){if(codecCtx_){avcodec_free_context(&codecCtx_);};}
    DecodBase(const DecodBase&) = delete;
    DecodBase& operator=(const DecodBase&) = delete;
    AVCodecContext* GetAVCodecContext() const
    {return codecCtx_;}
protected:
    bool is_initial_;
    std::mutex mutex_;
    qint32 video_index_;
    qint32 audio_index_;
    AVConfig config_;
    AVCodec* codec_;
    AVCodecContext *codecCtx_;
};

#endif //AV_COMMOEN_H
