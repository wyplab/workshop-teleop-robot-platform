#include "AudioRender.h"
#include <QMediaDevices>
#include <QAudioDevice>
#include <QDebug>

AudioRender::AudioRender()
{
}

AudioRender::~AudioRender()
{
    if(audioSink_)
    {
        audioSink_->stop();
        delete audioSink_;
        audioSink_ = nullptr;
    }
}

int AudioRender::AvailableBytes()
{
    //获取pcm大小
    // 未初始化时返回 0：调用方写的是 if(!AvailableBytes())，
    // 返回 -1 会被 !(-1)==false 误判成"有空间"。
    if(!audioSink_)
    {
        return 0;
    }
    // Qt6 的 QAudioSink 没有 periodSize()，直接看剩余可写空间
    return audioSink_->bytesFree();
}

bool AudioRender::InitAudio(int nChannels, int SampleRate, int nSampleSize)
{
    //初始化音频输出
    if(audioSink_ || is_initail_ || device_)
    {
        return true;
    }

    nSampleSize_ = nSampleSize;

    // Qt6 的格式设置：不再是 setCodec/setByteOrder/setSampleType
    audioFmt_.setSampleRate(SampleRate);
    audioFmt_.setChannelCount(nChannels);
    audioFmt_.setSampleFormat(QAudioFormat::Int16);

    // 取系统默认输出设备
    const QAudioDevice dev = QMediaDevices::defaultAudioOutput();
    if(dev.isNull())
    {
        qWarning() << "没有可用的音频输出设备";
        return false;
    }

    // 设备不支持请求格式时退回到它自己的首选格式
    if(!dev.isFormatSupported(audioFmt_))
    {
        audioFmt_ = dev.preferredFormat();
        qWarning() << "音频格式不被支持，改用设备首选格式:"
                   << audioFmt_.sampleRate() << audioFmt_.channelCount()
                   << audioFmt_.sampleFormat();
    }

    //创建输出
    audioSink_ = new QAudioSink(dev, audioFmt_);
    //设置缓冲区大小
    audioSink_->setBufferSize(409600);
    //设置音量（Qt6 是 0.0 ~ 1.0）
    audioSink_->setVolume(volume_);
    //创建接入设备
    device_ = audioSink_->start();
    if(!device_)
    {
        qWarning() << "音频设备启动失败:" << audioSink_->error();
        return false;
    }

    is_initail_ = true;
    return true;
}

void AudioRender::Write(AVFramePtr frame)
{
    //播放音频
    if(!device_ || !audioSink_ || nSampleSize_ == -1 || !frame || !frame->data[0])
    {
        return;
    }

    const qint64 total = static_cast<qint64>(frame->nb_samples * frame->channels) * (nSampleSize_ / 8);
    const char* data = reinterpret_cast<const char*>(frame->data[0]);
    qint64 written = 0;

    // QIODevice::write 可能只接受一部分数据，剩下的要补写，
    // 否则每帧都会丢一截 PCM，听起来就是持续的爆音/断音。
    while(written < total)
    {
        qint64 ret = device_->write(data + written, total - written);
        if(ret <= 0)
        {
            break;  // 设备缓冲满或出错，本帧剩下的丢弃
        }
        written += ret;
    }

    av_frame_unref(frame.get());
}
