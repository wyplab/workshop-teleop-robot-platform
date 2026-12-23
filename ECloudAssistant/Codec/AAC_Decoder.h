#ifndef AAC_DECODER_H
#define AAC_DECODER_H
#include <QThread>
#include <atomic>
#include "AV_Common.h"

class AudioResampler;

class AAC_Decoder : public QThread ,public DecodBase
{
    Q_OBJECT
public:
    AAC_Decoder(AVContext* ac,QObject* parent = nullptr);
    AAC_Decoder(const AAC_Decoder&) = delete;
    AAC_Decoder& operator=(const AAC_Decoder&) = delete;
    ~AAC_Decoder();

    int  Open(const AVCodecParameters* codecParamer);
    void Flush();

    inline bool isFull() const { return audio_queue_.size() > kMaxPacketQueue; }

    // 有界队列：满了丢最旧的包，音频解码跟不上时宁可丢也不要延迟堆积
    inline void put_packet(const AVPacketPtr packet)
    {
        while (audio_queue_.size() > kMaxPacketQueue)
        {
            AVPacketPtr drop;
            audio_queue_.pop(drop);
        }
        audio_queue_.push(packet);
    }

protected:
    void Close();
    virtual void run()override;

private:
    static const int kMaxPacketQueue = 50;

    std::atomic<bool> quit_{false};
    AVQueue<AVPacketPtr>   audio_queue_;
    AVContext*      avContext_ = nullptr;
    std::unique_ptr<AudioResampler> audioResampler_;
};
#endif
