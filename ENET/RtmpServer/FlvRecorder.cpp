#include "FlvRecorder.h"
#include "rtmp.h"
#include <cstring>
#include <unistd.h>
#include <sys/statvfs.h>

FlvRecorder::FlvRecorder()
{
}

FlvRecorder::~FlvRecorder()
{
    Close();
}

bool FlvRecorder::IsOpen() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return open_ && fp_ != nullptr;
}

bool FlvRecorder::IsAvcKeyFrame(uint8_t type, const char* data, uint32_t size)
{
    if (type != RTMP_VIDEO || !data || size < 2)
    {
        return false;
    }
    const uint8_t* p = reinterpret_cast<const uint8_t*>(data);
    uint8_t frame_type = (p[0] >> 4) & 0x0f;
    uint8_t codec_id = p[0] & 0x0f;
    uint8_t avc_pkt_type = p[1];
    return (frame_type == 1 && codec_id == RTMP_CODEC_ID_H264 && avc_pkt_type == 1);
}

std::string FlvRecorder::ExtractBaseName(const std::string& path)
{
    size_t pos = path.find_last_of("/\\");
    return (pos == std::string::npos) ? path : path.substr(pos + 1);
}

bool FlvRecorder::Open(const std::string& file_path, uint64_t segment_duration_ms)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (open_ || fp_)
    {
        return false;
    }

    failed_ = false;
    base_prefix_ = file_path;
    if (base_prefix_.size() > 4 &&
        base_prefix_.substr(base_prefix_.size() - 4) == ".flv")
    {
        base_prefix_.resize(base_prefix_.size() - 4);
    }

    segment_duration_ms_ = segment_duration_ms;
    index_path_ = base_prefix_ + ".idx";

    has_meta_data_ = false;
    cached_meta_data_.clear();
    cached_avc_seq_.clear();
    cached_aac_seq_.clear();

    current_seg_index_ = 0;
    seg_start_global_ts_ = 0;
    seg_last_global_ts_ = 0;
    has_key_frame_ = false;
    has_base_ts_ = false;
    base_ts_ = 0;
    last_global_rel_ts_ = 0;
    total_video_frames_ = 0;
    total_audio_frames_ = 0;
    total_bytes_ = 0;
    segments_.clear();
    keyframes_.clear();

    if (!OpenSegmentLocked(0, 0))
    {
        return false;
    }

    open_ = true;
    printf("[Recorder] started %s (segment=%llums idx=%s)\n",
           current_file_path_.c_str(),
           static_cast<unsigned long long>(segment_duration_ms_),
           index_path_.c_str());
    return true;
}

bool FlvRecorder::OpenSegmentLocked(uint32_t seg_idx, uint64_t start_global_ms)
{
    std::string seg_path;
    if (segment_duration_ms_ > 0)
    {
        char suffix[32] = {0};
        std::snprintf(suffix, sizeof(suffix), "_seg%03u.flv", seg_idx);
        seg_path = base_prefix_ + suffix;
    }
    else
    {
        seg_path = base_prefix_ + ".flv";
    }

    const auto slash=seg_path.find_last_of('/');
    const std::string dir=slash==std::string::npos?".":seg_path.substr(0,slash+1);
    struct statvfs st{};
    if (statvfs(dir.c_str(),&st)==0 && st.f_blocks && st.f_bavail*uint64_t(st.f_frsize)<16*1024*1024) {
        failed_=true;
        return false;
    }
    fp_ = std::fopen(seg_path.c_str(), "wbx");
    if (!fp_)
    {
        printf("[Recorder] failed to open %s\n", seg_path.c_str());
        return false;
    }

    // 标准 FLV v1 头部（9 字节）+ PreviousTagSize0（4 字节），关闭时回填真实音视频标志位
    static const uint8_t kFlvHeader[13] = {
        'F', 'L', 'V',
        0x01,
        0x05,
        0x00, 0x00, 0x00, 0x09,
        0x00, 0x00, 0x00, 0x00
    };
    if (std::fwrite(kFlvHeader, 1, sizeof(kFlvHeader), fp_) != sizeof(kFlvHeader))
    {
        std::fclose(fp_);
        fp_ = nullptr;
        return false;
    }

    current_file_path_ = seg_path;
    current_seg_index_ = seg_idx;
    seg_start_global_ts_ = start_global_ms;
    seg_last_global_ts_ = start_global_ms;
    seg_meta_written_ = false;
    seg_avc_seq_written_ = false;
    seg_aac_seq_written_ = false;
    seg_has_video_ = false;
    seg_has_audio_ = false;
    seg_video_frames_ = 0;
    total_bytes_ += sizeof(kFlvHeader);

    WriteCachedHeadersLocked();
    return true;
}

bool FlvRecorder::WriteCachedHeadersLocked()
{
    if (!fp_)
    {
        return false;
    }

    if (has_meta_data_ && !seg_meta_written_ && !cached_meta_data_.empty())
    {
        AmfEncoder encoder;
        encoder.encodeString("onMetaData", 10);
        encoder.encodeECMA(cached_meta_data_);
        if (WriteFlvTag(RTMP_NOTIFY, 0, encoder.data().get(), encoder.size()))
        {
            seg_meta_written_ = true;
        }
    }

    if (!cached_avc_seq_.empty() && !seg_avc_seq_written_)
    {
        if (WriteFlvTag(RTMP_VIDEO, 0, cached_avc_seq_.data(), static_cast<uint32_t>(cached_avc_seq_.size())))
        {
            seg_avc_seq_written_ = true;
            seg_has_video_ = true;
        }
    }

    if (!cached_aac_seq_.empty() && !seg_aac_seq_written_)
    {
        if (WriteFlvTag(RTMP_AUDIO, 0, cached_aac_seq_.data(), static_cast<uint32_t>(cached_aac_seq_.size())))
        {
            seg_aac_seq_written_ = true;
            seg_has_audio_ = true;
        }
    }
    return true;
}

void FlvRecorder::CloseSegmentLocked()
{
    if (!fp_)
    {
        return;
    }

    // 回填真实的 FLV Header flags（第 4 字节）
    uint8_t flags = 0;
    if (seg_has_audio_) flags |= 0x04;
    if (seg_has_video_) flags |= 0x01;
    if (flags != 0)
    {
        if (std::fseek(fp_,4,SEEK_SET)!=0 || std::fwrite(&flags,1,1,fp_)!=1) failed_=true;
    }

    if (std::ferror(fp_) || std::fflush(fp_)!=0 || ::fsync(fileno(fp_))!=0) failed_=true;
    if (std::fclose(fp_)!=0) failed_=true;
    fp_ = nullptr;

    if (seg_video_frames_ > 0 || seg_has_audio_)
    {
        SegmentEntry entry;
        entry.index = current_seg_index_;
        entry.start_ms = seg_start_global_ts_;
        entry.end_ms = seg_last_global_ts_;
        entry.filename = ExtractBaseName(current_file_path_);
        segments_.push_back(entry);
    }
}

void FlvRecorder::FlushIndexFileLocked()
{
    if (failed_ || index_path_.empty() || segments_.empty())
    {
        return;
    }

    const auto temp=index_path_+".tmp";
    FILE* idx_fp = std::fopen(temp.c_str(), "wb");
    if (!idx_fp)
    {
        failed_=true;
        return;
    }

    std::fprintf(idx_fp, "# TeleopFLVIndex v1\n");
    std::fprintf(idx_fp, "STREAM %s\n", ExtractBaseName(base_prefix_).c_str());
    std::fprintf(idx_fp, "TOTAL_DURATION_MS %llu\n",
                 static_cast<unsigned long long>(last_global_rel_ts_));

    for (size_t i = 0; i < segments_.size(); ++i)
    {
        const SegmentEntry& seg = segments_[i];
        std::fprintf(idx_fp, "SEGMENT %u %llu %llu %s\n",
                     seg.index,
                     static_cast<unsigned long long>(seg.start_ms),
                     static_cast<unsigned long long>(seg.end_ms),
                     seg.filename.c_str());
    }

    for (size_t i = 0; i < keyframes_.size(); ++i)
    {
        const KeyframeEntry& kf = keyframes_[i];
        std::fprintf(idx_fp, "KF %u %llu %llu %llu\n",
                     kf.seg_index,
                     static_cast<unsigned long long>(kf.global_ts_ms),
                     static_cast<unsigned long long>(kf.seg_ts_ms),
                     static_cast<unsigned long long>(kf.file_offset));
    }

    bool ok=!std::ferror(idx_fp) && std::fflush(idx_fp)==0 && ::fsync(fileno(idx_fp))==0;
    if(std::fclose(idx_fp)!=0) ok=false;
    if(!ok || std::rename(temp.c_str(),index_path_.c_str())!=0) {
        failed_=true;
        std::remove(temp.c_str());
    } else {
        std::fprintf(stderr,"{\"event\":\"index_commit\",\"segments\":%zu,\"duration_ms\":%llu}\n",
                     segments_.size(),(unsigned long long)last_global_rel_ts_);
    }
}

void FlvRecorder::Close()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!open_ && !fp_)
    {
        return;
    }

    CloseSegmentLocked();
    FlushIndexFileLocked();
    open_ = false;

    printf("[Recorder] closed %s (segments=%zu keyframes=%zu video=%llu audio=%llu duration=%llums bytes=%llu idx=%s)\n",
           current_file_path_.c_str(),
           segments_.size(),
           keyframes_.size(),
           static_cast<unsigned long long>(total_video_frames_),
           static_cast<unsigned long long>(total_audio_frames_),
           static_cast<unsigned long long>(last_global_rel_ts_),
           static_cast<unsigned long long>(total_bytes_),
           index_path_.c_str());
}

void FlvRecorder::WriteMetaData(AmfObjects meta_data)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!open_ || meta_data.empty())
    {
        return;
    }

    cached_meta_data_ = meta_data;
    has_meta_data_ = true;

    if (fp_ && !seg_meta_written_)
    {
        AmfEncoder encoder;
        encoder.encodeString("onMetaData", 10);
        encoder.encodeECMA(cached_meta_data_);
        if (WriteFlvTag(RTMP_NOTIFY, 0, encoder.data().get(), encoder.size()))
        {
            seg_meta_written_ = true;
        }
    }
}

void FlvRecorder::WriteMediaPacket(uint8_t type, uint64_t timestamp, const char* data, uint32_t size)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!open_ || !fp_ || !data || size == 0)
    {
        return;
    }

    if (type == RTMP_AVC_SEQUENCE_HEADER)
    {
        cached_avc_seq_.assign(data, data + size);
        if (!seg_avc_seq_written_ && WriteFlvTag(RTMP_VIDEO, 0, data, size))
        {
            seg_avc_seq_written_ = true;
            seg_has_video_ = true;
        }
        return;
    }

    if (type == RTMP_AAC_SEQUENCE_HEADER)
    {
        cached_aac_seq_.assign(data, data + size);
        if (!seg_aac_seq_written_ && WriteFlvTag(RTMP_AUDIO, 0, data, size))
        {
            seg_aac_seq_written_ = true;
            seg_has_audio_ = true;
        }
        return;
    }

    const bool is_kf = IsAvcKeyFrame(type, data, size);

    // 视频流必须从首个 IDR 关键帧开始落盘，保证回放首帧立即可解、无花屏
    if (!cached_avc_seq_.empty() && !has_key_frame_)
    {
        if (is_kf)
        {
            has_key_frame_ = true;
            has_base_ts_ = true;
            base_ts_ = timestamp;
            seg_start_global_ts_ = 0;
        }
        else
        {
            return;
        }
    }
    else if (!has_base_ts_)
    {
        has_base_ts_ = true;
        base_ts_ = timestamp;
        seg_start_global_ts_ = 0;
    }

    uint64_t global_rel_ts = (timestamp >= base_ts_) ? (timestamp - base_ts_) : 0;

    // 关键帧边界分段切盘：达到分段时长且当前包为 IDR 时切入新分段，新分段头自动重放元数据与序列头
    if (is_kf && segment_duration_ms_ > 0 && seg_video_frames_ > 0 &&
        global_rel_ts >= seg_start_global_ts_ + segment_duration_ms_)
    {
        CloseSegmentLocked();
        FlushIndexFileLocked();
        if(failed_){open_=false;return;}
        uint32_t next_idx = current_seg_index_ + 1;
        if (!OpenSegmentLocked(next_idx, global_rel_ts))
        {
            failed_=true;
            open_ = false;
            return;
        }
        printf("[Recorder] rotated to %s at global_ts=%llums\n",
               current_file_path_.c_str(),
               static_cast<unsigned long long>(global_rel_ts));
    }

    uint64_t seg_rel_ts = (global_rel_ts >= seg_start_global_ts_) ? (global_rel_ts - seg_start_global_ts_) : 0;
    if (global_rel_ts > last_global_rel_ts_)
    {
        last_global_rel_ts_ = global_rel_ts;
    }
    if (global_rel_ts > seg_last_global_ts_)
    {
        seg_last_global_ts_ = global_rel_ts;
    }

    if (type == RTMP_VIDEO)
    {
        long tag_offset = is_kf ? std::ftell(fp_) : -1;
        if (WriteFlvTag(RTMP_VIDEO, static_cast<uint32_t>(seg_rel_ts), data, size))
        {
            seg_has_video_ = true;
            ++seg_video_frames_;
            ++total_video_frames_;
            if (is_kf && tag_offset >= 0)
            {
                KeyframeEntry kf;
                kf.seg_index = current_seg_index_;
                kf.global_ts_ms = global_rel_ts;
                kf.seg_ts_ms = seg_rel_ts;
                kf.file_offset = static_cast<uint64_t>(tag_offset);
                keyframes_.push_back(kf);
            }
        }
    }
    else if (type == RTMP_AUDIO)
    {
        if (WriteFlvTag(RTMP_AUDIO, static_cast<uint32_t>(seg_rel_ts), data, size))
        {
            seg_has_audio_ = true;
            ++total_audio_frames_;
        }
    }
}

bool FlvRecorder::WriteFlvTag(uint8_t tag_type, uint32_t timestamp_ms, const char* data, uint32_t size)
{
    if (!fp_ || !data || size == 0 || size > 0x00FFFFFF)
    {
        return false;
    }

    uint8_t header[11];
    header[0] = tag_type;
    header[1] = static_cast<uint8_t>((size >> 16) & 0xFF);
    header[2] = static_cast<uint8_t>((size >> 8) & 0xFF);
    header[3] = static_cast<uint8_t>(size & 0xFF);
    header[4] = static_cast<uint8_t>((timestamp_ms >> 16) & 0xFF);
    header[5] = static_cast<uint8_t>((timestamp_ms >> 8) & 0xFF);
    header[6] = static_cast<uint8_t>(timestamp_ms & 0xFF);
    header[7] = static_cast<uint8_t>((timestamp_ms >> 24) & 0xFF);
    header[8] = 0;
    header[9] = 0;
    header[10] = 0;

    uint32_t prev_tag_size = 11 + size;
    uint8_t tail[4] = {
        static_cast<uint8_t>((prev_tag_size >> 24) & 0xFF),
        static_cast<uint8_t>((prev_tag_size >> 16) & 0xFF),
        static_cast<uint8_t>((prev_tag_size >> 8) & 0xFF),
        static_cast<uint8_t>(prev_tag_size & 0xFF)
    };

    if (std::fwrite(header, 1, sizeof(header), fp_) != sizeof(header) ||
        std::fwrite(data, 1, size, fp_) != size ||
        std::fwrite(tail, 1, sizeof(tail), fp_) != sizeof(tail))
    {
        failed_=true;
        return false;
    }

    total_bytes_ += sizeof(header) + size + sizeof(tail);
    return true;
}
