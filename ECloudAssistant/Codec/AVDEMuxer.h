#ifndef AVDEMUXER_H
#define AVDEMUXER_H
#include "AV_Common.h"
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class AAC_Decoder;
class H264_Decoder;
class AVDEMuxer
{
public:
    struct IdxSegment
    {
        int index = 0;
        int64_t start_ms = 0;
        int64_t end_ms = 0;
        std::string file_path;
    };

    struct IdxKeyframe
    {
        int seg_index = 0;
        int64_t global_ts_ms = 0;
        int64_t seg_ts_ms = 0;
        int64_t file_offset = 0;
    };

    AVDEMuxer(AVContext* ac);
    ~AVDEMuxer();
    bool Open(const std::string& path);
    // 按时间点（秒）定位起播帧：单文件走最近关键帧 seek，.idx 分段录像走时间索引跨段定位
    void Seek(double targetSec);
    using StreamCallBack = std::function<void(bool)>;
    inline void SetStreamCallBack(const StreamCallBack& cb){streamCb_ = cb;}

    // 客户端免转码录像控制（支持在 Open 前预设或播放过程中动态启停，自动按扩展名支持 .flv / .mp4）
    bool StartRecording(const std::string& outPath);
    void StopRecording();
    bool IsRecording() const;
    std::string GetRecordingPath() const;

protected:
    void Close();
    void FetchStream(const std::string& path);
    bool FetchStreamInfo(const std::string& path);
    double audioDuration();
    double videoDuration();
    static int InterruptFouction(void* arg);

private:
    bool LoadIndexFile(const std::string& idxPath);
    bool OpenInputFileOnDemuxThread(const std::string& filePath, bool isLiveStream, bool initDecoders);
    void PerformSeekOnDemuxThread(double targetSec);
    void FlushDecodersAndQueues();

    void SyncRecorderStateOnDemuxThread();
    bool OpenRecorderOnDemuxThread(const std::string& outPath);
    void WriteRecorderPacket(const AVPacket* pkt);
    void CloseRecorderOnDemuxThread();

    int videoIndex = -1;
    int audioIndex = -1;
    AVContext* avContext_;
    AVDictionary* avDict_;
    std::atomic_bool quit_{false};
    StreamCallBack streamCb_ = [](bool){};
    AVFormatContext* pFormateCtx_ = nullptr;
    std::unique_ptr<std::thread> readthread_;
    //解码器
    std::unique_ptr<AAC_Decoder> aacDecoder_;
    std::unique_ptr<H264_Decoder> h264Decoder_;

    // 多段 .idx 索引与 Seek 控制
    bool idx_mode_ = false;
    int current_seg_idx_ = 0;
    int64_t idx_total_duration_ms_ = 0;
    std::vector<IdxSegment> idx_segments_;
    std::vector<IdxKeyframe> idx_keyframes_;

    mutable std::mutex seek_mutex_;
    bool seek_requested_ = false;
    double seek_target_sec_ = 0.0;

    // 客户端录像状态（仅由 FetchStream 线程读写 FFmpeg 输出上下文）
    mutable std::mutex rec_mutex_;
    bool rec_want_active_ = false;
    std::string rec_target_path_;
    std::atomic<bool> rec_active_{false};

    AVFormatContext* recFmtCtx_ = nullptr;
    int recVideoOutIndex_ = -1;
    int recAudioOutIndex_ = -1;
    bool recHasKeyframe_ = false;
    bool recHasBaseDts_ = false;
    int64_t recVideoBaseDts_ = 0;
    int64_t recAudioBaseDts_ = 0;
    int64_t recLastVideoDts_ = AV_NOPTS_VALUE;
    int64_t recLastAudioDts_ = AV_NOPTS_VALUE;
    uint64_t recVideoPkts_ = 0;
    uint64_t recAudioPkts_ = 0;
    std::string recOpenPath_;
};

#endif // AVDEMUXER_H
