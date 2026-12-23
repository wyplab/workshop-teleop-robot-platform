#ifndef AUDIO_RENDER_H
#define AUDIO_RENDER_H
#include <QAudioSink>
#include <QAudioFormat>
#include <QIODevice>
#include <QtGlobal>
#include "AV_Common.h"

// Qt6 已移除 Qt5 的 QAudioOutput / QAudioFormat::setCodec 等接口，
// 播放侧改用 QAudioSink + 新的 QAudioFormat 设置方式。
class AudioRender
{
public:
    AudioRender();
    ~AudioRender();

    inline bool IsInit(){return is_initail_;}

    //获取缓冲区pcm大小
    int AvailableBytes();

    bool InitAudio(int nChannels,int SampleRate,int nSampleSize);

    //播放音频
    void Write(AVFramePtr frame);

private:
    bool is_initail_ = false;
    int  nSampleSize_ = -1;
    qreal volume_ = 0.5;    // Qt6 音量是 0.0 ~ 1.0
    QAudioFormat  audioFmt_;
    QIODevice*    device_ = nullptr;
    QAudioSink*   audioSink_ = nullptr;
};

#endif
