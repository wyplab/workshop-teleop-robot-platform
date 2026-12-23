#include "RtmpPushManager.h"
#include "GDISreenScapture.h"
#include "AAC_Encoder.h"
#include "H264Encoder.h"
#include "AudioCapture.h"
#include "H264Paraser.h"
#include "EventLoop.h"
#include <cstring>

namespace
{
    // 返回起始码长度（3 或 4），没有起始码返回 0
    uint32_t StartCodeLength(const uint8_t* data, uint32_t size)
    {
        if (data == nullptr || size < 3)
        {
            return 0;
        }
        if (data[0] == 0 && data[1] == 0 && data[2] == 1)
        {
            return 3;
        }
        if (size >= 4 && data[0] == 0 && data[1] == 0 && data[2] == 0 && data[3] == 1)
        {
            return 4;
        }
        return 0;
    }
}

RtmpPushManager::~RtmpPushManager()
{
    Close();
    if (loop_)
    {
        delete loop_;
        loop_ = nullptr;
    }
}

RtmpPushManager::RtmpPushManager()
{
    loop_ = new EventLoop(1);
}

void RtmpPushManager::SetVideoSource(std::unique_ptr<IVideoFrameSource> source)
{
    video_source_ = std::move(source);
}

bool RtmpPushManager::Open(const QString& str)
{
    // 上一次 Close() 留下的状态必须先清掉，否则复用的推流器起不来
    exit_ = false;

    if (!Init())
    {
        return false;
    }

    //通过推流器打开这个url
    if (pusher_->OpenUrl(str.toStdString(), 1000) < 0) //解析url失败
    {
        return false;
    }

    isConnect = true;

    //开始采集视频
    videoCaptureThread_.reset(new std::thread([this]() {
        this->EncodeVideo();
    }));
    //开始采集音频
    audioCaptureThread_.reset(new std::thread([this]() {
        this->EncodeAudio();
    }));
    return true;
}

bool RtmpPushManager::Init()
{
    // 没有指定来源就退化为屏幕采集，保持原有行为
    if (!video_source_)
    {
        video_source_.reset(new GDIScreenCapture());
    }

    //创建一个推流器
    pusher_ = RtmpPublisher::Create(loop_);
    if (!pusher_)
    {
        return false;
    }
    //设置块大小
    pusher_->SetChunkSize(60000);

    //创建视频采集
    if (!video_source_->Init())
    {
        return false;
    }

    // 采集器采集的像素要跟编码器初始化一致。
    // 屏幕采集在这里已经知道自己有多大；机器人端由构造时传入。
    quint32 width = video_source_->GetWidth();
    quint32 height = video_source_->GetHeight();
    if (width == 0 || height == 0)
    {
        width = 2560;
        height = 1440;
    }

    //视频编码（按分辨率选用合理码率，避免原实现 80Mbps 导致本机/局域网缓冲爆炸）
    const qint32 videoBitrateKbps = (width * height >= 1920 * 1080) ? 4000 : 1500;
    h264_encoder_.reset(new H264Encoder());
    if (!h264_encoder_->OPen(width, height, 30, videoBitrateKbps, AV_PIX_FMT_BGRA))
    {
        return false;
    }

    //音频采集与编码（无录音设备时降级为纯视频推流，不阻断主链路）
    bool hasAudio = false;
    audio_Capture_.reset(new AudioCapture());
    if (audio_Capture_->Init())
    {
        aac_encoder_.reset(new AACEncoder());
        if (aac_encoder_->Open(audio_Capture_->GetSamplerate(),
                               audio_Capture_->GetChannels(),
                               AV_SAMPLE_FMT_S16, 64))
        {
            hasAudio = true;
        }
        else
        {
            aac_encoder_.reset();
            audio_Capture_->Close();
            audio_Capture_.reset();
        }
    }
    else
    {
        audio_Capture_.reset();
    }

    //获取音频视频编码参数
    MediaInfo mediaInfo;
    mediaInfo.video_width = width;
    mediaInfo.video_height = height;
    mediaInfo.video_framerate = 30;
    uint8_t extradata[1024] = {0};
    int extradatdSize = 0;

    //获取H264编码参数
    extradatdSize = h264_encoder_->GetSequenceParams(extradata, 1024);
    if (extradatdSize <= 0)
    {
        return false;
    }

    //获取sps pps
    H264Paraser::Nal sps = H264Paraser::findNal(extradata, extradatdSize);
    if (sps.first != nullptr && sps.second != nullptr && (*sps.first & 0x1f) == 7) //sps数据
    {
        mediaInfo.sps_size = sps.second - sps.first + 1;
        mediaInfo.sps.reset(new uint8_t[mediaInfo.sps_size], std::default_delete<uint8_t[]>());
        memcpy(mediaInfo.sps.get(), sps.first, mediaInfo.sps_size);

        //pps
        H264Paraser::Nal pps = H264Paraser::findNal(
            sps.second + 1, extradatdSize - static_cast<int>(sps.second + 1 - extradata));
        if (pps.first != nullptr && pps.second != nullptr && (*pps.first & 0x1f) == 8) //pps数据
        {
            mediaInfo.pps_size = pps.second - pps.first + 1;
            mediaInfo.pps.reset(new uint8_t[mediaInfo.pps_size], std::default_delete<uint8_t[]>());
            memcpy(mediaInfo.pps.get(), pps.first, mediaInfo.pps_size);
        }
    }

    //添加音频参数
    if (hasAudio && aac_encoder_ && audio_Capture_)
    {
        uint32_t audioExtraSize = aac_encoder_->GetSpecificConfig(extradata, 1024);
        mediaInfo.audio_codec_id = RTMP_CODEC_ID_AAC;
        mediaInfo.audio_samplerate = audio_Capture_->GetSamplerate();
        mediaInfo.audio_channel = audio_Capture_->GetChannels();
        mediaInfo.audio_specific_config_size = audioExtraSize;
        if (audioExtraSize > 0)
        {
            mediaInfo.audio_specific_config.reset(
                new uint8_t[mediaInfo.audio_specific_config_size], std::default_delete<uint8_t[]>());
            memcpy(mediaInfo.audio_specific_config.get(), extradata, audioExtraSize);
        }
    }
    else
    {
        mediaInfo.audio_codec_id = 0;
        mediaInfo.audio_specific_config_size = 0;
    }

    //发送这个编码参数
    pusher_->SetMediaInfo(mediaInfo);
    return true;
}

void RtmpPushManager::Close()
{
    //结束采集线程
    exit_ = true;
    isConnect = false;

    // 先停线程再拆对象。
    // 原实现先关闭 pusher 再 join 采集线程，线程里还在用 pusher_，属于释放后使用。
    StopEncoder();
    StopCapture();

    if (pusher_)
    {
        if (pusher_->IsConnected())
        {
            pusher_->Close();
        }
        pusher_.reset();
    }
}

void RtmpPushManager::EncodeVideo()
{
    //我们控制发送速率 每一秒发送30张
    static Timestamp timeStamp;
    const uint32_t frameIntervalMs = 33;

    while (!exit_ && isConnect)
    {
        uint32_t elapsed = timeStamp.Elapsed();
        uint32_t delay = (elapsed > frameIntervalMs) ? 0 : (frameIntervalMs - elapsed);
        std::this_thread::sleep_for(std::chrono::milliseconds(delay));
        timeStamp.Reset();

        if (!video_source_ || !h264_encoder_ || !pusher_)
        {
            continue;
        }

        FrameContainer bgra_image;
        quint32 width = 0;
        quint32 height = 0;

        if (!video_source_->CaptureFrame(bgra_image, width, height))
        {
            continue;
        }
        if (bgra_image.empty())
        {
            continue;
        }

        //采集之后，我们需要编码
        FrameContainer out_frame;
        if (h264_encoder_->Encode(&bgra_image[0], width, height, bgra_image.size(), out_frame) > 0)
        {
            //编码之后开始推送
            if (!out_frame.empty())
            {
                PushVideo(&out_frame[0], static_cast<quint32>(out_frame.size()));
            }
        }
    }
}

void RtmpPushManager::EncodeAudio()
{
    if (!audio_Capture_ || !aac_encoder_)
    {
        return;
    }

    //准备buffer存放音频数据
    std::shared_ptr<uint8_t> pcm_buffer(new uint8_t[48000 * 8], std::default_delete<uint8_t[]>());
    //获取样本数
    uint32_t frame_samples = aac_encoder_->GetFrames();

    while (!exit_ && isConnect)
    {
        if (audio_Capture_ && audio_Capture_->GetSamples() >= static_cast<int>(frame_samples))
        {
            if (audio_Capture_->Read(pcm_buffer.get(), frame_samples) != frame_samples)
            {
                continue; //数据不全
            }
            //编码aac
            AVPacketPtr pkt_ptr = aac_encoder_->Encode(pcm_buffer.get(), frame_samples);
            if (pkt_ptr)
            {
                PushAudio(pkt_ptr->data, pkt_ptr->size);
            }
        }
        else
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
}

void RtmpPushManager::StopEncoder()
{
    if (videoCaptureThread_ && videoCaptureThread_->joinable())
    {
        videoCaptureThread_->join();
    }
    videoCaptureThread_.reset();

    if (audioCaptureThread_ && audioCaptureThread_->joinable())
    {
        audioCaptureThread_->join();
    }
    audioCaptureThread_.reset();

    //编码器
    if (h264_encoder_)
    {
        h264_encoder_->Close();
        h264_encoder_.reset();
    }

    if (aac_encoder_)
    {
        aac_encoder_->Close();
        aac_encoder_.reset();
    }
}

void RtmpPushManager::StopCapture()
{
    if (audio_Capture_)
    {
        audio_Capture_->Close();
        audio_Capture_.reset();
    }

    if (video_source_)
    {
        video_source_->Close();
        video_source_.reset();
    }
}

bool RtmpPushManager::IsKeyFrame(const uint8_t* data, uint32_t size)
{
    // 原实现先判断 3 字节起始码，导致 4 字节起始码(00 00 00 01)总是命中 3 字节分支，
    // 取到的类型字节是 0x01，于是永远判不出关键帧。
    uint32_t offset = StartCodeLength(data, size);
    if (offset == 0)
    {
        return false;
    }

    int type = data[offset] & 0x1f;
    return type == 5 || type == 7; //关键帧 / SPS
}

void RtmpPushManager::PushVideo(const quint8* data, quint32 size)
{
    if (data == nullptr || size == 0)
    {
        return;
    }

    // 直接将完整 Annex-B 帧交给 RtmpPublisher，由其拆分全部 NAL 并逐个按 AVCC 格式封装
    if (pusher_ && pusher_->IsConnected())
    {
        pusher_->PushVideoFrame(const_cast<uint8_t*>(data), size);
    }
}

void RtmpPushManager::PushAudio(const quint8* data, quint32 size)
{
    if (data == nullptr || size == 0)
    {
        return;
    }

    std::shared_ptr<uint8_t> frame(new uint8_t[size], std::default_delete<uint8_t[]>());
    memcpy(frame.get(), data, size);

    if (pusher_ && pusher_->IsConnected())
    {
        pusher_->PushAudioFrame(frame.get(), size);
    }
}
