#ifndef _RTMPSESSION_H_
#define _RTMPSESSION_H_
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include "amf.h"

class RtmpSink;
class RtmpConnection;
class AsyncRecorder;

class RtmpSession
{
public:
    using Ptr = std::shared_ptr<RtmpSession>;

    explicit RtmpSession(const std::string& stream_path = "",
                         const std::string& record_dir = "",
                         uint64_t record_segment_ms = 0);
    virtual ~RtmpSession();

    const std::string& GetStreamPath() const { return stream_path_; }

    void SetAvcSequenceHeader(std::shared_ptr<char> avcSequenceHeader, uint32_t avcSequenceHeaderSize);
    void SetAacSequenceHeader(std::shared_ptr<char> aacSequenceHeader, uint32_t aacSequenceHeaderSize);

    // session 添加客户端（推流端或拉流端）
    void AddSink(std::shared_ptr<RtmpSink> sink);
    // 移除客户端，返回当前剩余的活跃客户端数量
    int RemoveSink(std::shared_ptr<RtmpSink> sink);
    // 获取当前活跃客户端数量（推流端 + 拉流端）
    int GetClients();
    // 缓存并广播元数据（不持锁发送）
    void SendMetaData(AmfObjects& metaData);
    // 新观众补齐元数据与序列头，连接等待下一个实时关键帧。
    void SendMediaData(uint8_t type, uint64_t timestamp, std::shared_ptr<char> data, uint32_t size);

    // 获取推流对象
    std::shared_ptr<RtmpConnection> GetPublisher();

private:
    std::string BuildRecordFilePath() const;

    std::string stream_path_;
    std::string record_dir_;
    uint64_t record_segment_ms_ = 0;
    std::mutex mutex_;
    bool has_publisher_ = false;
    std::weak_ptr<RtmpSink> publisher_;
    std::unordered_map<uint32_t, std::weak_ptr<RtmpSink>> rtmp_sinks_;

    bool has_meta_data_ = false;
    AmfObjects meta_data_;

    std::shared_ptr<char> avc_sequence_header_;
    std::shared_ptr<char> aac_sequence_header_;
    uint32_t avc_sequence_header_size_ = 0;
    uint32_t aac_sequence_header_size_ = 0;

    std::shared_ptr<AsyncRecorder> recorder_;
};
#endif
