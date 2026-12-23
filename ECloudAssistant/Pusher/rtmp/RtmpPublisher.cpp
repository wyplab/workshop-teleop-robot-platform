#include "RtmpPublisher.h"
#include <vector>

namespace
{
    struct NalSpan
    {
        const uint8_t* ptr;
        uint32_t len;
    };

    // 从 Annex-B 字节流拆出全部 NAL 单元（支持 3/4 字节起始码）；若无起始码则视作单个裸 NAL
    std::vector<NalSpan> SplitAnnexBNals(const uint8_t* data, uint32_t size)
    {
        std::vector<NalSpan> nals;
        if (!data || size == 0)
        {
            return nals;
        }

        auto findStartCode = [&](uint32_t pos, uint32_t& scLen) -> uint32_t {
            for (uint32_t i = pos; i + 2 < size; ++i)
            {
                if (data[i] == 0 && data[i + 1] == 0)
                {
                    if (data[i + 2] == 1)
                    {
                        scLen = 3;
                        return i;
                    }
                    if (i + 3 < size && data[i + 2] == 0 && data[i + 3] == 1)
                    {
                        scLen = 4;
                        return i;
                    }
                }
            }
            scLen = 0;
            return size;
        };

        uint32_t scLen = 0;
        uint32_t firstPos = findStartCode(0, scLen);
        if (firstPos == size)
        {
            nals.push_back(NalSpan{data, size});
            return nals;
        }

        uint32_t nalStart = firstPos + scLen;
        while (nalStart < size)
        {
            uint32_t nextScLen = 0;
            uint32_t nextPos = findStartCode(nalStart, nextScLen);
            if (nextPos > nalStart)
            {
                nals.push_back(NalSpan{data + nalStart, nextPos - nalStart});
            }
            if (nextPos >= size)
            {
                break;
            }
            nalStart = nextPos + nextScLen;
        }
        return nals;
    }
}

std::shared_ptr<RtmpPublisher> RtmpPublisher::Create(EventLoop *loop)
{
    std::shared_ptr<RtmpPublisher> publisher(new RtmpPublisher(loop));
    return publisher;
}

RtmpPublisher::RtmpPublisher(EventLoop *event_loop)
    : event_loop_(event_loop)
{
}

RtmpPublisher::~RtmpPublisher()
{
    Close();
}

bool RtmpPublisher::SetVideoParameterSets(const uint8_t* extra, uint32_t size, MediaInfo info)
{
    if (!extra || !size) return false;
    std::vector<NalSpan> sets;
    unsigned lengthBytes = 0;
    if (extra[0] == 1) {
        // AVCDecoderConfigurationRecord carries counted SPS and PPS arrays.
        if (size < 7) return false;
        lengthBytes = (extra[4] & 3) + 1;
        uint32_t pos = 6;
        unsigned count = extra[5] & 31;
        for (int group = 0; group < 2; ++group) {
            if (group == 1) {
                if (pos >= size) return false;
                count = extra[pos++];
            }
            for (unsigned i = 0; i < count; ++i) {
                if (size - pos < 2) return false;
                uint32_t len = (uint32_t(extra[pos]) << 8) | extra[pos + 1];
                pos += 2;
                if (!len || len > size - pos) return false;
                sets.push_back({extra + pos, len});
                pos += len;
            }
        }
    } else {
        sets = SplitAnnexBNals(extra, size);
    }
    for (const auto& nal : sets) {
        const int type = nal.ptr[0] & 31;
        if (type != 7 && type != 8) continue;
        if (nal.len > 65535 || (type == 7 && nal.len < 4)) return false;
        std::shared_ptr<uint8_t> copy(new uint8_t[nal.len], std::default_delete<uint8_t[]>());
        memcpy(copy.get(), nal.ptr, nal.len);
        if (type == 7) { info.sps = copy; info.sps_size = nal.len; }
        else { info.pps = copy; info.pps_size = nal.len; }
    }
    if (!info.sps || !info.pps || SetMediaInfo(info) != 0) return false;
    nal_length_bytes_ = lengthBytes;
    return true;
}

int RtmpPublisher::SetMediaInfo(MediaInfo media_info)
{
    nal_length_bytes_ = 0;
    media_info_ = media_info;
    aac_sequence_header_.reset();
    aac_sequence_header_size_ = 0;
    avc_sequence_header_.reset();
    avc_sequence_header_size_ = 0;

    if (media_info_.audio_codec_id == RTMP_CODEC_ID_AAC)
    {
        if (media_info_.audio_specific_config && media_info_.audio_specific_config_size > 0)
        {
            aac_sequence_header_size_ = media_info_.audio_specific_config_size + 2;
            aac_sequence_header_.reset(new char[aac_sequence_header_size_], std::default_delete<char[]>());
            uint8_t* data = reinterpret_cast<uint8_t*>(aac_sequence_header_.get());
            data[0] = 0xAF;
            data[1] = 0;
            memcpy(data + 2, media_info_.audio_specific_config.get(), media_info_.audio_specific_config_size);
        }
        else
        {
            media_info_.audio_codec_id = 0;
        }
    }

    if (media_info_.video_codec_id == RTMP_CODEC_ID_H264)
    {
        if (media_info_.sps && media_info_.pps && media_info_.sps_size > 3 && media_info_.pps_size > 0)
        {
            if (media_info_.sps_size > 65535 || media_info_.pps_size > 65535) return -1;
            avc_sequence_header_.reset(new char[16 + media_info_.sps_size + media_info_.pps_size], std::default_delete<char[]>());
            uint8_t* data = reinterpret_cast<uint8_t*>(avc_sequence_header_.get());
            uint32_t index = 0;

            data[index++] = 0x17; // keyframe + AVC
            data[index++] = 0;    // AVC sequence header

            data[index++] = 0;
            data[index++] = 0;
            data[index++] = 0;

            data[index++] = 0x01;
            data[index++] = media_info_.sps.get()[1];
            data[index++] = media_info_.sps.get()[2];
            data[index++] = media_info_.sps.get()[3];
            data[index++] = 0xff;

            // sps nums (1)
            data[index++] = 0xE1;
            data[index++] = static_cast<uint8_t>((media_info_.sps_size >> 8) & 0xff);
            data[index++] = static_cast<uint8_t>(media_info_.sps_size & 0xff);
            memcpy(data + index, media_info_.sps.get(), media_info_.sps_size);
            index += media_info_.sps_size;

            // pps nums (1)
            data[index++] = 0x01;
            data[index++] = static_cast<uint8_t>((media_info_.pps_size >> 8) & 0xff);
            data[index++] = static_cast<uint8_t>(media_info_.pps_size & 0xff);
            memcpy(data + index, media_info_.pps.get(), media_info_.pps_size);
            index += media_info_.pps_size;

            avc_sequence_header_size_ = index;
        }
    }
    return 0;
}

int RtmpPublisher::OpenUrl(std::string url, int msec)
{
    (void)msec;
    if (ParseRtmpUrl(url) != 0)
    {
        return -1;
    }

    if (rtmp_conn_)
    {
        std::shared_ptr<RtmpConnection> con = rtmp_conn_;
        rtmp_conn_ = nullptr;
        con->DisConnect();
    }

    TcpSocket socket;
    if (socket.Create() == -1)
    {
        return -1;
    }
#ifdef ENET_PUBLISHER
    if (!socket.Connect(ip_, port_, msec))
#else
    if (!socket.Connect(ip_, port_))
#endif
    {
        socket.Close();
        return -1;
    }

    // 必须通过 Release() 移交 fd 所有权；原实现传 GetSocket()，栈上 TcpSocket 析构会立即关掉连接
    int fd = socket.Release();
    has_key_frame_ = false;
    timestamp_.Reset();

    rtmp_conn_.reset(new RtmpConnection(shared_from_this(), event_loop_->GetTaskSchduler().get(), fd));
#ifdef ENET_PUBLISHER
    rtmp_conn_->StartReading();
#endif
    rtmp_conn_->Handshake();
    return 0;
}

int RtmpPublisher::PushVideoFrame(uint8_t *data, uint32_t size, int64_t timestampMs)
{
    if (rtmp_conn_ == nullptr || rtmp_conn_->IsClosed() || data == nullptr || size == 0)
    {
        return -1;
    }

    // 等待 RTMP 握手 + connect + createStream + publish 全部完成后再发送媒体数据
    if (!rtmp_conn_->IsPublishing())
    {
        return 0;
    }

    if (media_info_.video_codec_id != RTMP_CODEC_ID_H264)
    {
        return 0;
    }

    // 拆分 Annex-B 多 NAL，过滤 SPS/PPS/AUD（已放入 AVC 序列头），按 AVCC 4 字节大端长度逐个封装
    std::vector<NalSpan> all_nals;
    if (nal_length_bytes_) {
        uint32_t pos = 0;
        while (pos < size) {
            if (size - pos < nal_length_bytes_) return -1;
            uint32_t len = 0;
            for (unsigned i = 0; i < nal_length_bytes_; ++i) len = (len << 8) | data[pos++];
            if (!len || len > size - pos) return -1;
            all_nals.push_back({data + pos, len});
            pos += len;
        }
    } else {
        all_nals = SplitAnnexBNals(data, size);
    }
    std::vector<NalSpan> payload_nals;
    payload_nals.reserve(all_nals.size());
    bool is_keyframe = false;
    uint32_t avcc_data_size = 0;

    for (const auto& nal : all_nals)
    {
        if (nal.len == 0)
        {
            continue;
        }
        uint8_t nal_type = nal.ptr[0] & 0x1f;
        if (nal_type == 7 || nal_type == 8 || nal_type == 9)
        {
            continue;
        }
        if (nal_type == 5)
        {
            is_keyframe = true;
        }
        payload_nals.push_back(nal);
        avcc_data_size += 4 + nal.len;
    }

    if (payload_nals.empty() || avcc_data_size == 0)
    {
        return 0;
    }

    if (!has_key_frame_)
    {
        if (!is_keyframe)
        {
            return 0;
        }

        has_key_frame_ = true;
        timestamp_.Reset();

        // 推流首帧前下发 onMetaData，帮助拉流端秒开探测流参数
        AmfObjects meta;
        if (media_info_.video_width > 0)
        {
            meta["width"] = AmfObject(static_cast<double>(media_info_.video_width));
        }
        if (media_info_.video_height > 0)
        {
            meta["height"] = AmfObject(static_cast<double>(media_info_.video_height));
        }
        if (media_info_.video_framerate > 0)
        {
            meta["framerate"] = AmfObject(static_cast<double>(media_info_.video_framerate));
        }
        meta["videocodecid"] = AmfObject(static_cast<double>(RTMP_CODEC_ID_H264));
        if (aac_sequence_header_ && aac_sequence_header_size_ > 0)
        {
            meta["audiocodecid"] = AmfObject(static_cast<double>(RTMP_CODEC_ID_AAC));
            if (media_info_.audio_samplerate > 0)
            {
                meta["audiosamplerate"] = AmfObject(static_cast<double>(media_info_.audio_samplerate));
            }
            meta["stereo"] = AmfObject(media_info_.audio_channel >= 2);
        }
        rtmp_conn_->SendMetaData(meta);

        if (avc_sequence_header_ && avc_sequence_header_size_ > 0)
        {
            rtmp_conn_->SendVideoData(0, avc_sequence_header_, avc_sequence_header_size_);
        }
        if (aac_sequence_header_ && aac_sequence_header_size_ > 0)
        {
            // 修复原实现错走 SendVideoData 的 Bug
            rtmp_conn_->SendAudioData(0, aac_sequence_header_, aac_sequence_header_size_);
        }
    }

    uint64_t timestamp = timestampMs >= 0 ? timestampMs : timestamp_.Elapsed();
    uint32_t playload_size = 5 + avcc_data_size;
    std::shared_ptr<char> playload(new char[playload_size], std::default_delete<char[]>());
    uint8_t* body = reinterpret_cast<uint8_t*>(playload.get());
    uint32_t index = 0;

    body[index++] = is_keyframe ? 0x17 : 0x27;
    body[index++] = 1; // AVC NALU
    body[index++] = 0; // composition time
    body[index++] = 0;
    body[index++] = 0;

    for (const auto& nal : payload_nals)
    {
        body[index++] = static_cast<uint8_t>((nal.len >> 24) & 0xff);
        body[index++] = static_cast<uint8_t>((nal.len >> 16) & 0xff);
        body[index++] = static_cast<uint8_t>((nal.len >> 8) & 0xff);
        body[index++] = static_cast<uint8_t>(nal.len & 0xff);
        memcpy(body + index, nal.ptr, nal.len);
        index += nal.len;
    }

    rtmp_conn_->SendVideoData(timestamp, playload, playload_size);
    return 0;
}

int RtmpPublisher::PushAudioFrame(uint8_t *data, uint32_t size)
{
    if (rtmp_conn_ == nullptr || rtmp_conn_->IsClosed() || data == nullptr || size == 0)
    {
        return -1;
    }
    if (!rtmp_conn_->IsPublishing())
    {
        return 0;
    }
    if (media_info_.audio_codec_id == RTMP_CODEC_ID_AAC && has_key_frame_)
    {
        uint64_t timestamp = timestamp_.Elapsed();
        uint32_t play_size = size + 2;
        std::shared_ptr<char> playload(new char[play_size], std::default_delete<char[]>());
        playload.get()[0] = static_cast<char>(0xAF);
        playload.get()[1] = 1;
        memcpy(playload.get() + 2, data, size);
        rtmp_conn_->SendAudioData(timestamp, playload, play_size);
    }
    return 0;
}

void RtmpPublisher::Close()
{
    if (rtmp_conn_)
    {
        std::shared_ptr<RtmpConnection> con = rtmp_conn_;
        rtmp_conn_ = nullptr;
        con->DisConnect();
        has_key_frame_ = false;
    }
}

bool RtmpPublisher::IsConnected()
{
    if (rtmp_conn_)
    {
        return (!rtmp_conn_->IsClosed());
    }
    return false;
}

bool RtmpPublisher::IsKeyFrame(uint8_t *data, uint32_t size)
{
    auto nals = SplitAnnexBNals(data, size);
    for (const auto& nal : nals)
    {
        if (nal.len > 0)
        {
            uint8_t nal_type = nal.ptr[0] & 0x1f;
            if (nal_type == 5)
            {
                return true;
            }
        }
    }
    return false;
}
