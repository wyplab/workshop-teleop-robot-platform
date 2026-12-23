#ifndef H264_DECODER_H
#define H264_DECODER_H
#include <QThread>
#include <atomic>
#include "AV_Common.h"

class VideoConverter;

class H264_Decoder : public QThread ,public DecodBase
{
    Q_OBJECT
public:
    H264_Decoder(AVContext* ac,QObject* parent = nullptr);
    ~H264_Decoder();

    int  Open(const AVCodecParameters* codecParamer);
    void Flush();

    inline bool isFull() const { return video_queue_.size() > kMaxPacketQueue; }

    // 有界队列：满了丢最旧的包，避免解码跟不上时延迟无限堆积。
    //
    // 但 H.264 的帧间预测依赖参考帧，随便丢中间的 P 帧会让解码器一路报
    // "Missing reference picture / illegal short term buffer state"，
    // 直到下一个 IDR 之前画面都是花的或者干脆不出。
    // 所以丢包之后进入「等关键帧」状态，非 IDR 的包统统丢掉，见到 IDR 再恢复。
    inline void put_packet(const AVPacketPtr packet)
    {
        if (!packet || !packet->data || packet->size <= 0)
        {
            return;
        }

        if (wait_keyframe_)
        {
            if (!IsKeyFrame(packet.get()))
            {
                return;
            }
            wait_keyframe_ = false;
        }

        // 实时流队列满时丢旧包防延迟堆积；本地录像回放靠 AVDEMuxer 背压，不丢帧
        if (!avContext_ || avContext_->is_live_stream.load())
        {
            while (video_queue_.size() > kMaxPacketQueue)
            {
                AVPacketPtr drop;
                video_queue_.pop(drop);
                wait_keyframe_ = true;
            }
        }
        video_queue_.push(packet);
    }

    // 优先信任解封装器标记的 AV_PKT_FLAG_KEY（兼容 FLV/MP4 的 AVCC 与 RTMP 封装），
    // 未标记时再回退扫描 Annex-B 起始码判断 IDR (NAL type 5)。
    static bool IsKeyFrame(const AVPacket* pkt)
    {
        if (!pkt || !pkt->data || pkt->size <= 0)
        {
            return false;
        }
        if (pkt->flags & AV_PKT_FLAG_KEY)
        {
            return true;
        }
        const uint8_t* p = pkt->data;
        const int n = pkt->size;
        for (int i = 0; i + 4 < n; )
        {
            int sc = 0;
            if (p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 1)
            {
                sc = 3;
            }
            else if (p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 0 && p[i + 3] == 1)
            {
                sc = 4;
            }

            if (sc == 0)
            {
                ++i;
                continue;
            }

            const int nalType = p[i + sc] & 0x1F;
            if (nalType == 5)
            {
                return true;
            }
            i += sc + 1;
        }
        return false;
    }

protected:
    void Close();
    virtual void run()override;

private:
    static const int kMaxPacketQueue = 10;

    std::atomic<bool> quit_{false};
    std::atomic<bool> wait_keyframe_{false};   // 丢过包，等下一个 IDR 再恢复解码
    AVFramePtr yuv_frame_ = nullptr;
    AVQueue<AVPacketPtr> video_queue_;
    AVContext*    avContext_ = nullptr;
    std::unique_ptr<VideoConverter> videoConver_;
};

#endif
