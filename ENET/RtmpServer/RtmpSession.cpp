#include "RtmpSession.h"
#include "RtmpSink.h"
#include "rtmp.h"
#include "RtmpConnection.h"
#include "AsyncRecorder.h"
#include <cstdio>
#include <ctime>
#include <unistd.h>
#include <chrono>

RtmpSession::RtmpSession(const std::string& stream_path,
                         const std::string& record_dir,
                         uint64_t record_segment_ms)
    : stream_path_(stream_path)
    , record_dir_(record_dir)
    , record_segment_ms_(record_segment_ms)
{
}

RtmpSession::~RtmpSession()
{
    if (recorder_)
    {
        recorder_->Close();
        recorder_.reset();
    }
}

std::string RtmpSession::BuildRecordFilePath() const
{
    std::string sanitized;
    sanitized.reserve(stream_path_.size());
    for (size_t i = 0; i < stream_path_.size(); ++i)
    {
        char c = stream_path_[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_')
        {
            sanitized.push_back(c);
        }
        else if (c == '/' && !sanitized.empty())
        {
            sanitized.push_back('_');
        }
    }
    if (sanitized.empty())
    {
        sanitized = "stream";
    }

    std::time_t now = std::time(nullptr);
    std::tm tm_buf;
    localtime_r(&now, &tm_buf);
    char ts[32] = {0};
    std::strftime(ts, sizeof(ts), "%Y%m%d_%H%M%S", &tm_buf);

    std::string dir = record_dir_;
    while (!dir.empty() && dir.back() == '/')
    {
        dir.pop_back();
    }
    static std::atomic<uint64_t> serial{0};
    const auto ticks=std::chrono::steady_clock::now().time_since_epoch().count();
    return dir + "/" + sanitized.substr(0,96) + "_" + ts + "_" + std::to_string(getpid()) +
        "_" + std::to_string(ticks) + "_" + std::to_string(++serial) + ".flv";
}

void RtmpSession::SetAvcSequenceHeader(std::shared_ptr<char> avcSequenceHeader, uint32_t avcSequenceHeaderSize)
{
    std::lock_guard<std::mutex> lock(mutex_);
    avc_sequence_header_ = avcSequenceHeader;
    avc_sequence_header_size_ = avcSequenceHeaderSize;
}

void RtmpSession::SetAacSequenceHeader(std::shared_ptr<char> aacSequenceHeader, uint32_t aacSequenceHeaderSize)
{
    std::lock_guard<std::mutex> lock(mutex_);
    aac_sequence_header_ = aacSequenceHeader;
    aac_sequence_header_size_ = aacSequenceHeaderSize;
}

void RtmpSession::AddSink(std::shared_ptr<RtmpSink> sink)
{
    if (!sink)
    {
        return;
    }

    std::vector<std::shared_ptr<RtmpSink>> existing_players;
    std::shared_ptr<AsyncRecorder> old_recorder;
    std::shared_ptr<AsyncRecorder> new_recorder;
    std::string record_file;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        rtmp_sinks_[sink->GetId()] = sink;
        if (sink->IsPublisher())
        {
            has_meta_data_ = false;
            meta_data_.clear();
            avc_sequence_header_.reset();
            aac_sequence_header_.reset();
            avc_sequence_header_size_ = 0;
            aac_sequence_header_size_ = 0;
            has_publisher_ = true;
            publisher_ = sink;

            old_recorder = std::move(recorder_);
            if (!record_dir_.empty())
            {
                new_recorder = std::make_shared<AsyncRecorder>();
                record_file = BuildRecordFilePath();
                recorder_ = new_recorder;
            }

            // 如果之前已有等待中的观众，重置它们的播放状态，确保新推流头能重新送达
            for (auto iter = rtmp_sinks_.begin(); iter != rtmp_sinks_.end(); )
            {
                auto conn = iter->second.lock();
                if (!conn)
                {
                    iter = rtmp_sinks_.erase(iter);
                }
                else
                {
                    if (conn->IsPlayer())
                    {
                        existing_players.push_back(conn);
                    }
                    ++iter;
                }
            }
        }
    }

    if (old_recorder)
    {
        old_recorder->Close();
    }
    if (new_recorder && !record_file.empty())
    {
        if (!new_recorder->Open(record_file, record_segment_ms_))
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (recorder_ == new_recorder)
            {
                recorder_.reset();
            }
        }
    }

    for (auto& player : existing_players)
    {
        player->ResetPlaybackState();
    }
}

int RtmpSession::RemoveSink(std::shared_ptr<RtmpSink> sink)
{
    std::vector<std::shared_ptr<RtmpSink>> remaining_players;
    std::shared_ptr<AsyncRecorder> closing_recorder;
    int alive = 0;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (sink)
        {
            if (sink->IsPublisher())
            {
                has_meta_data_ = false;
                meta_data_.clear();
                avc_sequence_header_.reset();
                aac_sequence_header_.reset();
                avc_sequence_header_size_ = 0;
                aac_sequence_header_size_ = 0;
                has_publisher_ = false;
                publisher_.reset();
                closing_recorder = std::move(recorder_);
            }
            rtmp_sinks_.erase(sink->GetId());
        }

        for (auto iter = rtmp_sinks_.begin(); iter != rtmp_sinks_.end(); )
        {
            auto conn = iter->second.lock();
            if (!conn)
            {
                iter = rtmp_sinks_.erase(iter);
            }
            else
            {
                ++alive;
                if (sink && sink->IsPublisher() && conn->IsPlayer())
                {
                    remaining_players.push_back(conn);
                }
                ++iter;
            }
        }
    }

    if (closing_recorder)
    {
        closing_recorder->Close();
    }

    for (auto& player : remaining_players)
    {
        player->SendUnpublishNotify();
    }

    return alive;
}

int RtmpSession::GetClients()
{
    std::lock_guard<std::mutex> lock(mutex_);
    int clients = 0;
    for (auto iter = rtmp_sinks_.begin(); iter != rtmp_sinks_.end(); )
    {
        auto conn = iter->second.lock();
        if (!conn)
        {
            iter = rtmp_sinks_.erase(iter);
        }
        else
        {
            ++clients;
            ++iter;
        }
    }
    return clients;
}

void RtmpSession::SendMetaData(AmfObjects& metaData)
{
    std::vector<std::shared_ptr<RtmpSink>> players;
    std::shared_ptr<AsyncRecorder> recorder;
    AmfObjects meta_copy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        meta_data_ = metaData;
        has_meta_data_ = !meta_data_.empty();
        meta_copy = meta_data_;
        recorder = recorder_;

        for (auto iter = rtmp_sinks_.begin(); iter != rtmp_sinks_.end(); )
        {
            auto conn = iter->second.lock();
            if (!conn)
            {
                iter = rtmp_sinks_.erase(iter);
            }
            else
            {
                if (conn->IsPlayer())
                {
                    players.push_back(conn);
                }
                ++iter;
            }
        }
    }

    if (recorder && !meta_copy.empty())
    {
        recorder->WriteMetaData(meta_copy);
    }

    // 释放会话锁后再发包，避免写错触发 OnClose -> RemoveSink 造成自死锁
    for (auto& player : players)
    {
        player->SendMetaData(meta_copy);
    }
}

void RtmpSession::SendMediaData(uint8_t type, uint64_t timestamp, std::shared_ptr<char> data, uint32_t size)
{
    std::vector<std::shared_ptr<RtmpSink>> new_players;
    std::vector<std::shared_ptr<RtmpSink>> live_players;
    std::shared_ptr<AsyncRecorder> recorder;

    bool has_meta = false;
    AmfObjects meta_copy;
    std::shared_ptr<char> avc_hdr;
    uint32_t avc_hdr_size = 0;
    std::shared_ptr<char> aac_hdr;
    uint32_t aac_hdr_size = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        recorder = recorder_;

        for (auto iter = rtmp_sinks_.begin(); iter != rtmp_sinks_.end(); )
        {
            auto conn = iter->second.lock();
            if (!conn)
            {
                iter = rtmp_sinks_.erase(iter);
            }
            else
            {
                if (conn->IsPlayer())
                {
                    if (!conn->IsPlaying())
                    {
                        new_players.push_back(conn);
                    }
                    else
                    {
                        live_players.push_back(conn);
                    }
                }
                ++iter;
            }
        }

        if (!new_players.empty())
        {
            has_meta = has_meta_data_;
            if (has_meta)
            {
                meta_copy = meta_data_;
            }
            avc_hdr = avc_sequence_header_;
            avc_hdr_size = avc_sequence_header_size_;
            aac_hdr = aac_sequence_header_;
            aac_hdr_size = aac_sequence_header_size_;
        }
    }

    // 锁外落盘（免转码直写 FLV）与网络广播
    if (recorder && data && size > 0)
    {
        recorder->WriteMediaPacket(type, timestamp, data, size);
    }

    const bool is_seq_hdr = (type == RTMP_AVC_SEQUENCE_HEADER || type == RTMP_AAC_SEQUENCE_HEADER);
    for (auto& player : new_players)
    {
        if (has_meta)
        {
            player->SendMetaData(meta_copy);
        }
        if (avc_hdr && avc_hdr_size > 0)
        {
            player->SendMediaData(RTMP_AVC_SEQUENCE_HEADER, 0, avc_hdr, avc_hdr_size);
        }
        if (aac_hdr && aac_hdr_size > 0)
        {
            player->SendMediaData(RTMP_AAC_SEQUENCE_HEADER, 0, aac_hdr, aac_hdr_size);
        }

        if (!is_seq_hdr)
        {
            player->SendMediaData(type, timestamp, data, size);
        }
    }

    const uint64_t live_ts = is_seq_hdr ? 0 : timestamp;
    for (auto& player : live_players)
    {
        player->SendMediaData(type, live_ts, data, size);
    }
}

std::shared_ptr<RtmpConnection> RtmpSession::GetPublisher()
{
    std::lock_guard<std::mutex> lock(mutex_);
    auto publisher = publisher_.lock();
    if (publisher)
    {
        return std::dynamic_pointer_cast<RtmpConnection>(publisher);
    }
    return nullptr;
}
