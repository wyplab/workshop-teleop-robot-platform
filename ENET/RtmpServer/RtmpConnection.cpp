#include "RtmpConnection.h"
#include "rtmp.h"
#include "RtmpServer.h"
#include <cstdio>

RtmpConnection::RtmpConnection(std::shared_ptr<RtmpServer> rtmp_server, TaskScheduler* scheduler, int socket)
    : RtmpConnection(scheduler, socket, rtmp_server.get())
{
    handshake_.reset(new RtmpHandshake(RtmpHandshake::HANDSHAKE_C0C1));
    rtmp_server_ = rtmp_server;
}

RtmpConnection::RtmpConnection(TaskScheduler* scheduler, int socket, Rtmp* rtmp)
    : TcpConnection(scheduler, socket)
    , rtmp_chunk_(new RtmpChunk())
    , state_(HANDSHAKE)
{
    peer_width_ = rtmp->GetPeerBandwidth();
    ackonwledgement_size_ = rtmp->GetAcknowledgementSize();
    max_chunk_size_ = rtmp->GetChunkSize();
    stream_path_ = rtmp->GetStreamPath();
    stream_name_ = rtmp->GetStreamName();
    app_ = rtmp->GetApp();

    this->SetReadCallback([this](std::shared_ptr<TcpConnection> conn, BufferReader& buffer) {
        return this->OnRead(buffer);
    });

    this->SetCloseCallback([this](std::shared_ptr<TcpConnection> conn) {
        this->OnClose();
    });
}

RtmpConnection::~RtmpConnection()
{
}

void RtmpConnection::ResetPlaybackState()
{
    is_playing_.store(false);
    meta_data_sent_.store(false);
    has_key_frame = false;
    avc_sequence_header_.reset();
    aac_sequence_header_.reset();
    avc_sequence_header_size_ = 0;
    aac_sequence_header_szie_ = 0;
}

void RtmpConnection::SendUnpublishNotify()
{
    ResetPlaybackState();
    if (this->IsClosed() || state_ != START_PLAY)
    {
        return;
    }

    AmfObjects objects;
    objects["level"] = AmfObject(std::string("status"));
    objects["code"] = AmfObject(std::string("NetStream.Play.UnpublishNotify"));
    objects["description"] = AmfObject(stream_path_ + " is now unpublished.");

    AmfObjects empty;
    AmfEncoder encoder;
    encoder.encodeString("onStatus", 8);
    encoder.encodeNumber(0);
    encoder.encodeObjects(empty);
    encoder.encodeObjects(objects);
    SendInvokeMessage(RTMP_CHUNK_INVOKE_ID, encoder.data(), encoder.size());
    printf("[RtmpConnection] sent NetStream.Play.UnpublishNotify to sink=%u stream=%s\n",
           GetId(), stream_path_.c_str());
}

bool RtmpConnection::OnRead(BufferReader& buffer)
{
    bool ret = true;
    if (handshake_->IsCompleted())
    {
        ret = HandleChunk(buffer);
    }
    else
    {
        std::shared_ptr<char> res(new char[4096], std::default_delete<char[]>());
        int res_size = handshake_->Parse(buffer, res.get(), 4096);
        if (res_size < 0)
        {
            ret = false;
        }
        if (res_size > 0)
        {
            this->Send(res.get(), res_size);
        }
        if (handshake_->IsCompleted())
        {
            if (buffer.ReadableBytes() > 0)
            {
                ret = HandleChunk(buffer);
            }
        }
    }
    return ret;
}

void RtmpConnection::OnClose()
{
    this->HandleDeleteStream();
}

bool RtmpConnection::HandleChunk(BufferReader& buffer)
{
    int ret = -1;
    do
    {
        RtmpMessage rtmp_msg;
        ret = rtmp_chunk_->Parse(buffer, rtmp_msg);
        if (ret >= 0)
        {
            if (rtmp_msg.IsCompleted())
            {
                if (!HandleMessage(rtmp_msg))
                {
                    return false;
                }
            }
            if (ret == 0)
            {
                break;
            }
        }
        else
        {
            return false;
        }
    } while (buffer.ReadableBytes() > 0);
    return true;
}

bool RtmpConnection::HandleMessage(RtmpMessage& rtmp_msg)
{
    bool ret = true;
    switch (rtmp_msg.type_id)
    {
    case RTMP_VIDEO:
        ret = HandleVideo(rtmp_msg);
        break;
    case RTMP_AUDIO:
        ret = HandleAudio(rtmp_msg);
        break;
    case RTMP_INVOKE:
        ret = HandleInvoke(rtmp_msg);
        break;
    case RTMP_NOTIFY:
        ret = HandleNotify(rtmp_msg);
        break;
    case RTMP_SET_CHUNK_SIZE:
        if (rtmp_msg.lenght >= 4 && rtmp_msg.playload)
        {
            rtmp_chunk_->SetInChunkSize(ReadUint32BE(rtmp_msg.playload.get()));
        }
        break;
    default:
        break;
    }
    return ret;
}

bool RtmpConnection::HandleInvoke(RtmpMessage& rtmp_msg)
{
    bool ret = true;
    amf_decoder_.reset();

    int bytes_used = amf_decoder_.decode(rtmp_msg.playload.get(), rtmp_msg.lenght, 1);
    if (bytes_used < 0)
    {
        printf("bytes_used < 0\n");
        return false;
    }

    std::string method = amf_decoder_.getString();
    if (rtmp_msg.stream_id == 0)
    {
        bytes_used += amf_decoder_.decode(rtmp_msg.playload.get() + bytes_used, rtmp_msg.lenght - bytes_used);
        if (method == "connect")
        {
            ret = HandleConnect();
        }
        else if (method == "createStream")
        {
            ret = HandleCreateStream();
        }
        else if (method == "deleteStream" || method == "DeleteStream")
        {
            ret = HandleDeleteStream();
        }
    }
    else if (rtmp_msg.stream_id == stream_id_)
    {
        bytes_used += amf_decoder_.decode(rtmp_msg.playload.get() + bytes_used, rtmp_msg.lenght - bytes_used, 3);
        stream_name_ = amf_decoder_.getString();
        if (!stream_name_.empty())
        {
            stream_path_ = "/" + app_ + "/" + stream_name_;
        }

        if (rtmp_msg.lenght > static_cast<uint32_t>(bytes_used))
        {
            bytes_used += amf_decoder_.decode(rtmp_msg.playload.get() + bytes_used, rtmp_msg.lenght - bytes_used);
        }

        if (method == "publish")
        {
            ret = HandlePublish();
        }
        else if (method == "play")
        {
            ret = HandlePlay();
        }
        else if (method == "DeleteStream" || method == "deleteStream")
        {
            ret = HandleDeleteStream();
        }
    }
    return ret;
}

bool RtmpConnection::HandleNotify(RtmpMessage& rtmp_msg)
{
    amf_decoder_.reset();

    int bytes_used = amf_decoder_.decode(rtmp_msg.playload.get(), rtmp_msg.lenght, 1);
    if (bytes_used < 0)
    {
        return false;
    }

    std::string method = amf_decoder_.getString();
    if (method == "@setDataFrame")
    {
        amf_decoder_.reset();
        int sub_used = amf_decoder_.decode(rtmp_msg.playload.get() + bytes_used,
                                           rtmp_msg.lenght - bytes_used, 1);
        if (sub_used < 0)
        {
            return false;
        }
        bytes_used += sub_used;
        method = amf_decoder_.getString();
    }

    if (method == "onMetaData")
    {
        amf_decoder_.reset();
        if (static_cast<uint32_t>(bytes_used) < rtmp_msg.lenght &&
            amf_decoder_.decode(rtmp_msg.playload.get() + bytes_used,
                                rtmp_msg.lenght - bytes_used) >= 0)
        {
            meta_data_ = amf_decoder_.getObjects();
        }

        auto session = rtmp_session_;
        if (session && !meta_data_.empty())
        {
            session->SendMetaData(meta_data_);
        }
    }
    return true;
}

bool RtmpConnection::HandleAudio(RtmpMessage& rtmp_msg)
{
    if (!rtmp_msg.playload || rtmp_msg.lenght < 2)
    {
        return true;
    }

    uint8_t type = RTMP_AUDIO;
    uint8_t* playload = reinterpret_cast<uint8_t*>(rtmp_msg.playload.get());
    uint8_t sound_format = (playload[0] >> 4) & 0x0f;

    auto server = rtmp_server_.lock();
    if (!server)
    {
        return false;
    }

    auto session = rtmp_session_;
    if (!session)
    {
        return false;
    }

    uint64_t ts = rtmp_msg._timestamp;
    if (sound_format == RTMP_CODEC_ID_AAC && playload[1] == 0)
    {
        aac_sequence_header_szie_ = rtmp_msg.lenght;
        aac_sequence_header_.reset(new char[rtmp_msg.lenght], std::default_delete<char[]>());
        memcpy(aac_sequence_header_.get(), rtmp_msg.playload.get(), aac_sequence_header_szie_);

        session->SetAacSequenceHeader(aac_sequence_header_, aac_sequence_header_szie_);
        type = RTMP_AAC_SEQUENCE_HEADER;
        ts = 0;
    }

    session->SendMediaData(type, ts, rtmp_msg.playload, rtmp_msg.lenght);
    return true;
}

bool RtmpConnection::HandleVideo(RtmpMessage& rtmp_msg)
{
    if (!rtmp_msg.playload || rtmp_msg.lenght < 2)
    {
        return true;
    }

    uint8_t type = RTMP_VIDEO;
    uint8_t* playload = reinterpret_cast<uint8_t*>(rtmp_msg.playload.get());

    uint8_t frame_type = (playload[0] >> 4) & 0x0f;
    uint8_t code_id = playload[0] & 0x0f;

    auto server = rtmp_server_.lock();
    if (!server)
    {
        return false;
    }

    auto session = rtmp_session_;
    if (!session)
    {
        return false;
    }

    uint64_t ts = rtmp_msg._timestamp;
    if (frame_type == 1 && code_id == RTMP_CODEC_ID_H264 && playload[1] == 0)
    {
        avc_sequence_header_size_ = rtmp_msg.lenght;
        avc_sequence_header_.reset(new char[rtmp_msg.lenght], std::default_delete<char[]>());
        memcpy(avc_sequence_header_.get(), rtmp_msg.playload.get(), avc_sequence_header_size_);

        session->SetAvcSequenceHeader(avc_sequence_header_, avc_sequence_header_size_);
        type = RTMP_AVC_SEQUENCE_HEADER;
        ts = 0;
    }

    session->SendMediaData(type, ts, rtmp_msg.playload, rtmp_msg.lenght);
    return true;
}

bool RtmpConnection::HandleConnect()
{
    if (!amf_decoder_.hasObject("app"))
    {
        return false;
    }

    AmfObject amfObj = amf_decoder_.getObject("app");
    app_ = amfObj.amf_string;
    if (app_.empty())
    {
        return false;
    }

    SendAcknowlegement();
    SetPeerBandWidth();
    SetChunkSize();

    AmfObjects objects;
    amf_encoder_.reset();
    amf_encoder_.encodeString("_result", 7);
    amf_encoder_.encodeNumber(amf_decoder_.getNumber());

    objects["fmsVer"] = AmfObject(std::string("FMS/4,5,0,297"));
    objects["capabilities"] = AmfObject(255.0);
    objects["mode"] = AmfObject(1.0);
    amf_encoder_.encodeObjects(objects);

    objects.clear();
    objects["level"] = AmfObject(std::string("status"));
    objects["code"] = AmfObject(std::string("NetConnection.Connect.Success"));
    objects["description"] = AmfObject(std::string("Connection succeeded"));
    objects["objectEncoding"] = AmfObject(0.0);
    amf_encoder_.encodeObjects(objects);
    SendInvokeMessage(RTMP_CHUNK_INVOKE_ID, amf_encoder_.data(), amf_encoder_.size());
    printf("HandleConnect app=%s\n", app_.c_str());
    return true;
}

bool RtmpConnection::HandleCreateStream()
{
    int stream_id = rtmp_chunk_->GetStreamId();

    AmfObjects objects;
    amf_encoder_.reset();
    amf_encoder_.encodeString("_result", 7);
    amf_encoder_.encodeNumber(amf_decoder_.getNumber());
    amf_encoder_.encodeObjects(objects);
    amf_encoder_.encodeNumber(stream_id);
    SendInvokeMessage(RTMP_CHUNK_INVOKE_ID, amf_encoder_.data(), amf_encoder_.size());
    stream_id_ = stream_id;
    return true;
}

bool RtmpConnection::HandlePublish()
{
    auto server = rtmp_server_.lock();
    if (!server)
    {
        return false;
    }

    AmfObjects objects;
    amf_encoder_.reset();
    amf_encoder_.encodeString("onStatus", 8);
    amf_encoder_.encodeNumber(0);
    amf_encoder_.encodeObjects(objects);

    bool is_error = false;
    if (server->HasPublisher(stream_path_))
    {
        printf("HasPublisher %s\n", stream_path_.c_str());
        is_error = true;
        objects["level"] = AmfObject(std::string("error"));
        objects["code"] = AmfObject(std::string("NetStream.Publish.BadName"));
        objects["description"] = AmfObject(std::string("Stream already publishing."));
    }
    else if (state_ == START_PUBLISH)
    {
        printf("START_PUBLISH duplicate %s\n", stream_path_.c_str());
        is_error = true;
        objects["level"] = AmfObject(std::string("error"));
        objects["code"] = AmfObject(std::string("NetStream.Publish.BadConnection"));
        objects["description"] = AmfObject(std::string("Stream already publishing."));
    }
    else
    {
        objects["level"] = AmfObject(std::string("status"));
        objects["code"] = AmfObject(std::string("NetStream.Publish.Start"));
        objects["description"] = AmfObject(std::string("Start publishing."));

        rtmp_session_ = server->GetSession(stream_path_);
    }

    amf_encoder_.encodeObjects(objects);
    SendInvokeMessage(RTMP_CHUNK_INVOKE_ID, amf_encoder_.data(), amf_encoder_.size());

    if (is_error)
    {
        return false;
    }

    state_ = START_PUBLISH;
    is_publishing_.store(true);

    if (rtmp_session_)
    {
        rtmp_session_->AddSink(std::dynamic_pointer_cast<RtmpSink>(shared_from_this()));
    }
    server->NotifyEvent("publish.start", stream_path_);
    return true;
}

bool RtmpConnection::HandlePlay()
{
    auto server = rtmp_server_.lock();
    if (!server)
    {
        return false;
    }

    AmfObjects empty_objs;
    AmfObjects objects;

    // onStatus(0, NULL, NetStream.Play.Reset)
    amf_encoder_.reset();
    amf_encoder_.encodeString("onStatus", 8);
    amf_encoder_.encodeNumber(0);
    amf_encoder_.encodeObjects(empty_objs);
    objects["level"] = AmfObject(std::string("status"));
    objects["code"] = AmfObject(std::string("NetStream.Play.Reset"));
    objects["description"] = AmfObject(std::string("Resetting and playing stream."));
    amf_encoder_.encodeObjects(objects);
    if (!SendInvokeMessage(RTMP_CHUNK_INVOKE_ID, amf_encoder_.data(), amf_encoder_.size()))
    {
        return false;
    }

    // onStatus(0, NULL, NetStream.Play.Start)
    objects.clear();
    amf_encoder_.reset();
    amf_encoder_.encodeString("onStatus", 8);
    amf_encoder_.encodeNumber(0);
    amf_encoder_.encodeObjects(empty_objs);
    objects["level"] = AmfObject(std::string("status"));
    objects["code"] = AmfObject(std::string("NetStream.Play.Start"));
    objects["description"] = AmfObject(std::string("Started playing."));
    amf_encoder_.encodeObjects(objects);
    if (!SendInvokeMessage(RTMP_CHUNK_INVOKE_ID, amf_encoder_.data(), amf_encoder_.size()))
    {
        return false;
    }

    // |RtmpSampleAccess
    amf_encoder_.reset();
    amf_encoder_.encodeString("|RtmpSampleAccess", 17);
    amf_encoder_.encodeBoolean(true);
    amf_encoder_.encodeBoolean(true);
    if (!this->SendNotifyMessage(RTMP_CHUNK_DATA_ID, amf_encoder_.data(), amf_encoder_.size()))
    {
        return false;
    }

    state_ = START_PLAY;
    rtmp_session_ = server->GetSession(stream_path_);
    if (rtmp_session_)
    {
        rtmp_session_->AddSink(std::dynamic_pointer_cast<RtmpSink>(shared_from_this()));
    }

    server->NotifyEvent("play.start", stream_path_);
    return true;
}

bool RtmpConnection::HandleDeleteStream()
{
    auto session = std::move(rtmp_session_);
    if (!session)
    {
        return true;
    }

    const bool was_publisher = (state_ == START_PUBLISH) || is_publishing_.load();
    const bool was_player = (state_ == START_PLAY) || is_playing_.load();

    // 同步从会话摘除：SendMetaData / SendMediaData 已不在持锁状态下调用 Send，不会发生自死锁
    auto self_sink = std::dynamic_pointer_cast<RtmpSink>(shared_from_this());
    session->RemoveSink(self_sink);

    if (auto server = rtmp_server_.lock())
    {
        if (was_publisher)
        {
            server->NotifyEvent("publish.stop", stream_path_);
        }
        else if (was_player)
        {
            server->NotifyEvent("play.stop", stream_path_);
        }
    }

    is_playing_.store(false);
    is_publishing_.store(false);
    meta_data_sent_.store(false);
    has_key_frame = false;
    state_ = START_DELETE_STREAM;
    rtmp_chunk_->Clear();

    // 释放对 session 的最后一个强引用时，RtmpSession 立刻析构并触发 session.destroy
    session.reset();
    return true;
}

void RtmpConnection::SetPeerBandWidth()
{
    std::shared_ptr<char> data(new char[5], std::default_delete<char[]>());
    WriteUint32BE(data.get(), peer_width_);
    data.get()[4] = 2;
    RtmpMessage rtmp_msg;
    rtmp_msg.type_id = RTMP_BANDWIDTH_SIZE;
    rtmp_msg.playload = data;
    rtmp_msg.lenght = 5;
    SendRtmpChunks(RTMP_CHUNK_CONTROL_ID, rtmp_msg);
}

void RtmpConnection::SendAcknowlegement()
{
    std::shared_ptr<char> data(new char[4], std::default_delete<char[]>());
    WriteUint32BE(data.get(), ackonwledgement_size_);

    RtmpMessage rtmp_msg;
    rtmp_msg.type_id = RTMP_ACK_SIZE;
    rtmp_msg.playload = data;
    rtmp_msg.lenght = 4;
    SendRtmpChunks(RTMP_CHUNK_CONTROL_ID, rtmp_msg);
}

void RtmpConnection::SetChunkSize()
{
    rtmp_chunk_->SetOutChunkSize(max_chunk_size_);
    std::shared_ptr<char> data(new char[4], std::default_delete<char[]>());
    WriteUint32BE(data.get(), max_chunk_size_);
    RtmpMessage rtmp_msg;
    rtmp_msg.type_id = RTMP_SET_CHUNK_SIZE;
    rtmp_msg.playload = data;
    rtmp_msg.lenght = 4;
    SendRtmpChunks(RTMP_CHUNK_CONTROL_ID, rtmp_msg);
}

bool RtmpConnection::SendInvokeMessage(uint32_t csid, std::shared_ptr<char> playload, uint32_t playload_size)
{
    if (this->IsClosed())
    {
        return false;
    }

    RtmpMessage rtmp_msg;
    rtmp_msg.type_id = RTMP_INVOKE;
    rtmp_msg._timestamp = 0;
    rtmp_msg.stream_id = stream_id_;
    rtmp_msg.playload = playload;
    rtmp_msg.lenght = playload_size;
    SendRtmpChunks(csid, rtmp_msg);
    return true;
}

bool RtmpConnection::SendNotifyMessage(uint32_t csid, std::shared_ptr<char> playload, uint32_t playload_size)
{
    if (this->IsClosed())
    {
        return false;
    }

    RtmpMessage rtmp_msg;
    rtmp_msg.type_id = RTMP_NOTIFY;
    rtmp_msg._timestamp = 0;
    rtmp_msg.stream_id = stream_id_;
    rtmp_msg.playload = playload;
    rtmp_msg.lenght = playload_size;
    SendRtmpChunks(csid, rtmp_msg);
    return true;
}

bool RtmpConnection::IsKeyFrame(std::shared_ptr<char> data, uint32_t size)
{
    if (!data || size < 2)
    {
        return false;
    }
    const uint8_t* p = reinterpret_cast<const uint8_t*>(data.get());
    uint8_t frame_type = (p[0] >> 4) & 0x0f;
    uint8_t code_id = p[0] & 0x0f;
    uint8_t avc_pkt_type = p[1];
    return (frame_type == 1 && code_id == RTMP_CODEC_ID_H264 && avc_pkt_type == 1);
}

bool RtmpConnection::SendRtmpChunks(uint32_t csid, RtmpMessage& rtmp_msg)
{
    uint32_t chunks = (rtmp_msg.lenght > 0) ? ((rtmp_msg.lenght - 1) / max_chunk_size_ + 1) : 1;
    uint32_t capacity = rtmp_msg.lenght + chunks * 8 + 1024;
    std::shared_ptr<char> buffer(new char[capacity], std::default_delete<char[]>());
    int size = rtmp_chunk_->CreateChunk(csid, rtmp_msg, buffer.get(), capacity);
    return size > 0 && SendStream(std::move(buffer), size);
}

bool RtmpConnection::SendMetaData(AmfObjects metaData)
{
    if (this->IsClosed() || metaData.empty())
    {
        return false;
    }

    bool expected = false;
    if (!meta_data_sent_.compare_exchange_strong(expected, true))
    {
        return true;
    }

    // 局部编码器，避免推流线程与拉流线程共享 amf_encoder_ 产生竞态
    AmfEncoder encoder;
    encoder.encodeString("onMetaData", 10);
    encoder.encodeECMA(metaData);
    if (!SendNotifyMessage(RTMP_CHUNK_DATA_ID, encoder.data(), encoder.size()))
    {
        meta_data_sent_.store(false);
        return false;
    }
    return true;
}

bool RtmpConnection::SendMediaData(uint8_t type, uint64_t timestamp, std::shared_ptr<char> playload, uint32_t playload_size)
{
    if (this->IsClosed() || !playload || playload_size == 0)
    {
        return false;
    }

    is_playing_.store(true);

    if (type == RTMP_AVC_SEQUENCE_HEADER)
    {
        has_key_frame = false;
        avc_sequence_header_ = playload;
        avc_sequence_header_size_ = playload_size;
    }
    else if (type == RTMP_AAC_SEQUENCE_HEADER)
    {
        aac_sequence_header_ = playload;
        aac_sequence_header_szie_ = playload_size;
    }

    if (!has_key_frame && (type == RTMP_VIDEO || avc_sequence_header_size_ > 0) &&
        type != RTMP_AVC_SEQUENCE_HEADER &&
        type != RTMP_AAC_SEQUENCE_HEADER)
    {
        if (type == RTMP_VIDEO && avc_sequence_header_size_ > 0 && IsKeyFrame(playload, playload_size))
        {
            has_key_frame = true;
        }
        else
        {
            return true;
        }
    }

    RtmpMessage rtmp_msg;
    rtmp_msg._timestamp = (type == RTMP_AVC_SEQUENCE_HEADER || type == RTMP_AAC_SEQUENCE_HEADER) ? 0 : timestamp;
    rtmp_msg.stream_id = stream_id_;
    rtmp_msg.playload = playload;
    rtmp_msg.lenght = playload_size;

    if (type == RTMP_VIDEO || type == RTMP_AVC_SEQUENCE_HEADER)
    {
        rtmp_msg.type_id = RTMP_VIDEO;
        return SendRtmpChunks(RTMP_CHUNK_VIDEO_ID, rtmp_msg);
    }
    else if (type == RTMP_AUDIO || type == RTMP_AAC_SEQUENCE_HEADER)
    {
        rtmp_msg.type_id = RTMP_AUDIO;
        return SendRtmpChunks(RTMP_CHUNK_AUDIO_ID, rtmp_msg);
    }
    return true;
}
