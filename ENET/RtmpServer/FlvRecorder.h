#ifndef _FLV_RECORDER_H_
#define _FLV_RECORDER_H_

#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>
#include "amf.h"

// 服务端免转码 FLV 录像器：
// 1. 直接将 RtmpSession 收到的 AMF 元数据、AVC/AAC 序列头及音视频 tag 写入标准 FLV 文件；
// 2. 支持按关键帧（IDR）对齐切分时段（segment_duration_ms > 0），新分段自动补齐元数据与序列头；
// 3. 记录每段起止时间与关键帧时间-字节偏移索引（.idx），供回放按时间点快速定位起播帧；
// 4. 每段关闭时回填准确的 FLV Header 音视频标志位。
class FlvRecorder
{
public:
    struct SegmentEntry
    {
        uint32_t index = 0;
        uint64_t start_ms = 0;
        uint64_t end_ms = 0;
        std::string filename; // 相对索引文件同目录的文件名
    };

    struct KeyframeEntry
    {
        uint32_t seg_index = 0;
        uint64_t global_ts_ms = 0;
        uint64_t seg_ts_ms = 0;
        uint64_t file_offset = 0;
    };

    FlvRecorder();
    ~FlvRecorder();

    FlvRecorder(const FlvRecorder&) = delete;
    FlvRecorder& operator=(const FlvRecorder&) = delete;

    // file_path: 目标路径（可带或不带 .flv 后缀）
    // segment_duration_ms: 0=单文件录制，>0=按关键帧分段（单位 ms）
    bool Open(const std::string& file_path, uint64_t segment_duration_ms = 0);
    void Close();
    bool IsOpen() const;
    bool Failed() const { std::lock_guard<std::mutex> guard(mutex_); return failed_; }

    void WriteMetaData(AmfObjects meta_data);
    void WriteMediaPacket(uint8_t type, uint64_t timestamp, const char* data, uint32_t size);

    const std::string& GetFilePath() const { return current_file_path_; }
    const std::string& GetIndexPath() const { return index_path_; }

private:
    bool OpenSegmentLocked(uint32_t seg_idx, uint64_t start_global_ms);
    void CloseSegmentLocked();
    void FlushIndexFileLocked();
    bool WriteFlvTag(uint8_t tag_type, uint32_t timestamp_ms, const char* data, uint32_t size);
    bool WriteCachedHeadersLocked();
    static bool IsAvcKeyFrame(uint8_t type, const char* data, uint32_t size);
    static std::string ExtractBaseName(const std::string& path);

    mutable std::mutex mutex_;
    FILE* fp_ = nullptr;
    bool open_ = false;
    bool failed_ = false;
    std::string base_prefix_;       // 不含 .flv 后缀的路径前缀
    std::string current_file_path_;
    std::string index_path_;
    uint64_t segment_duration_ms_ = 0;

    // 缓存头信息，供分段切换时自动补写到新分段头部
    bool has_meta_data_ = false;
    AmfObjects cached_meta_data_;
    std::vector<char> cached_avc_seq_;
    std::vector<char> cached_aac_seq_;

    // 当前分段写入状态
    uint32_t current_seg_index_ = 0;
    uint64_t seg_start_global_ts_ = 0;
    uint64_t seg_last_global_ts_ = 0;
    bool seg_meta_written_ = false;
    bool seg_avc_seq_written_ = false;
    bool seg_aac_seq_written_ = false;
    bool seg_has_video_ = false;
    bool seg_has_audio_ = false;
    uint64_t seg_video_frames_ = 0;

    // 会话级统计与索引
    bool has_key_frame_ = false;
    bool has_base_ts_ = false;
    uint64_t base_ts_ = 0;
    uint64_t last_global_rel_ts_ = 0;
    uint64_t total_video_frames_ = 0;
    uint64_t total_audio_frames_ = 0;
    uint64_t total_bytes_ = 0;

    std::vector<SegmentEntry> segments_;
    std::vector<KeyframeEntry> keyframes_;
};

#endif
