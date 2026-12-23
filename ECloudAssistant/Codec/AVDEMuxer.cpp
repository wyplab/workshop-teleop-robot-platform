#include "AVDEMuxer.h"
#include "H264_Decoder.h"
#include "AAC_Decoder.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <sstream>

namespace
{
    bool EndsWithCaseInsensitive(const std::string& s, const std::string& suffix)
    {
        if (s.size() < suffix.size())
        {
            return false;
        }
        const size_t offset = s.size() - suffix.size();
        for (size_t i = 0; i < suffix.size(); ++i)
        {
            if (std::tolower(static_cast<unsigned char>(s[offset + i])) !=
                std::tolower(static_cast<unsigned char>(suffix[i])))
            {
                return false;
            }
        }
        return true;
    }

    std::string ParentDirOf(const std::string& path)
    {
        const size_t slash = path.find_last_of("/\\");
        if (slash == std::string::npos)
        {
            return std::string();
        }
        return path.substr(0, slash + 1);
    }
}

AVDEMuxer::AVDEMuxer(AVContext *ac)
    : avContext_(ac)
    , avDict_(nullptr)
    , readthread_(nullptr)
{
    aacDecoder_.reset(new AAC_Decoder(avContext_));
    h264Decoder_.reset(new H264_Decoder(avContext_));

    pFormateCtx_ = avformat_alloc_context();
    pFormateCtx_->interrupt_callback.callback = InterruptFouction;
    pFormateCtx_->interrupt_callback.opaque = this;
}

AVDEMuxer::~AVDEMuxer()
{
    Close();
}

void AVDEMuxer::Seek(double targetSec)
{
    if (targetSec < 0.0)
    {
        targetSec = 0.0;
    }
    std::lock_guard<std::mutex> lock(seek_mutex_);
    seek_target_sec_ = targetSec;
    seek_requested_ = true;
}

bool AVDEMuxer::StartRecording(const std::string& outPath)
{
    if (outPath.empty())
    {
        return false;
    }
    std::lock_guard<std::mutex> lock(rec_mutex_);
    rec_target_path_ = outPath;
    rec_want_active_ = true;
    return true;
}

void AVDEMuxer::StopRecording()
{
    std::lock_guard<std::mutex> lock(rec_mutex_);
    rec_want_active_ = false;
}

bool AVDEMuxer::IsRecording() const
{
    if (rec_active_.load())
    {
        return true;
    }
    std::lock_guard<std::mutex> lock(rec_mutex_);
    return rec_want_active_;
}

std::string AVDEMuxer::GetRecordingPath() const
{
    std::lock_guard<std::mutex> lock(rec_mutex_);
    return rec_target_path_;
}

bool AVDEMuxer::Open(const std::string &path)
{
    readthread_.reset(new std::thread([this, path]() {
        this->FetchStream(path);
    }));
    return true;
}

void AVDEMuxer::Close()
{
    quit_ = true;
    if (readthread_)
    {
        if (readthread_->joinable())
        {
            readthread_->join();
            readthread_.reset();
            readthread_ = nullptr;
        }
    }
    // avformat_open_input may update the dictionary until the read thread exits.
    av_dict_free(&avDict_);
    CloseRecorderOnDemuxThread();
    if (pFormateCtx_)
    {
        avformat_close_input(&pFormateCtx_);
        pFormateCtx_ = nullptr;
    }
}

void AVDEMuxer::SyncRecorderStateOnDemuxThread()
{
    bool wantActive = false;
    std::string targetPath;
    {
        std::lock_guard<std::mutex> lock(rec_mutex_);
        wantActive = rec_want_active_;
        targetPath = rec_target_path_;
    }

    if (wantActive && !recFmtCtx_)
    {
        if (!OpenRecorderOnDemuxThread(targetPath))
        {
            std::lock_guard<std::mutex> lock(rec_mutex_);
            rec_want_active_ = false;
        }
    }
    else if (!wantActive && recFmtCtx_)
    {
        CloseRecorderOnDemuxThread();
    }
    else if (wantActive && recFmtCtx_ && targetPath != recOpenPath_)
    {
        CloseRecorderOnDemuxThread();
        if (!OpenRecorderOnDemuxThread(targetPath))
        {
            std::lock_guard<std::mutex> lock(rec_mutex_);
            rec_want_active_ = false;
        }
    }
}

bool AVDEMuxer::OpenRecorderOnDemuxThread(const std::string& outPath)
{
    if (!pFormateCtx_ || outPath.empty())
    {
        return false;
    }

    AVFormatContext* outCtx = nullptr;
    if (avformat_alloc_output_context2(&outCtx, nullptr, nullptr, outPath.c_str()) < 0 || !outCtx)
    {
        qWarning() << "[Recorder] 无法创建输出封装上下文:" << QString::fromStdString(outPath);
        return false;
    }

    int outVideoIdx = -1;
    int outAudioIdx = -1;

    if (videoIndex >= 0)
    {
        AVStream* inStream = pFormateCtx_->streams[videoIndex];
        AVStream* outStream = avformat_new_stream(outCtx, nullptr);
        if (!outStream || avcodec_parameters_copy(outStream->codecpar, inStream->codecpar) < 0)
        {
            avformat_free_context(outCtx);
            return false;
        }
        outStream->codecpar->codec_tag = 0;
        outStream->time_base = inStream->time_base;
        outVideoIdx = outStream->index;
    }

    if (audioIndex >= 0)
    {
        AVStream* inStream = pFormateCtx_->streams[audioIndex];
        AVStream* outStream = avformat_new_stream(outCtx, nullptr);
        if (!outStream || avcodec_parameters_copy(outStream->codecpar, inStream->codecpar) < 0)
        {
            avformat_free_context(outCtx);
            return false;
        }
        outStream->codecpar->codec_tag = 0;
        outStream->time_base = inStream->time_base;
        outAudioIdx = outStream->index;
    }

    if (outVideoIdx < 0 && outAudioIdx < 0)
    {
        avformat_free_context(outCtx);
        return false;
    }

    if (!(outCtx->oformat->flags & AVFMT_NOFILE))
    {
        if (avio_open(&outCtx->pb, outPath.c_str(), AVIO_FLAG_WRITE) < 0)
        {
            qWarning() << "[Recorder] 打开输出文件失败:" << QString::fromStdString(outPath);
            avformat_free_context(outCtx);
            return false;
        }
    }

    if (avformat_write_header(outCtx, nullptr) < 0)
    {
        qWarning() << "[Recorder] 写入封装头失败:" << QString::fromStdString(outPath);
        if (!(outCtx->oformat->flags & AVFMT_NOFILE))
        {
            avio_closep(&outCtx->pb);
        }
        avformat_free_context(outCtx);
        return false;
    }

    recFmtCtx_ = outCtx;
    recVideoOutIndex_ = outVideoIdx;
    recAudioOutIndex_ = outAudioIdx;
    recHasKeyframe_ = (outVideoIdx < 0); // 无视频轨时直接开始写音频
    recHasBaseDts_ = false;
    recVideoBaseDts_ = 0;
    recAudioBaseDts_ = 0;
    recLastVideoDts_ = AV_NOPTS_VALUE;
    recLastAudioDts_ = AV_NOPTS_VALUE;
    recVideoPkts_ = 0;
    recAudioPkts_ = 0;
    recOpenPath_ = outPath;
    rec_active_.store(true);

    qDebug() << "[Recorder] 客户端开始录像:" << QString::fromStdString(outPath);
    return true;
}

void AVDEMuxer::WriteRecorderPacket(const AVPacket* pkt)
{
    if (!recFmtCtx_ || !pkt)
    {
        return;
    }

    const bool isVideo = (pkt->stream_index == videoIndex && recVideoOutIndex_ >= 0);
    const bool isAudio = (pkt->stream_index == audioIndex && recAudioOutIndex_ >= 0);
    if (!isVideo && !isAudio)
    {
        return;
    }

    // 等到首个视频关键帧再落盘，确保本地录像首帧即可正常解码
    if (!recHasKeyframe_)
    {
        if (isVideo && (pkt->flags & AV_PKT_FLAG_KEY))
        {
            recHasKeyframe_ = true;
        }
        else
        {
            return;
        }
    }

    AVPacket* outPkt = av_packet_clone(pkt);
    if (!outPkt)
    {
        return;
    }

    AVStream* inStream = pFormateCtx_->streams[pkt->stream_index];
    const int outIdx = isVideo ? recVideoOutIndex_ : recAudioOutIndex_;
    AVStream* outStream = recFmtCtx_->streams[outIdx];

    int64_t rawDts = (outPkt->dts != AV_NOPTS_VALUE) ? outPkt->dts : outPkt->pts;
    int64_t rawPts = (outPkt->pts != AV_NOPTS_VALUE) ? outPkt->pts : rawDts;
    if (rawDts == AV_NOPTS_VALUE)
    {
        rawDts = 0;
        rawPts = 0;
    }

    if (!recHasBaseDts_)
    {
        recHasBaseDts_ = true;
        if (isVideo)
        {
            recVideoBaseDts_ = rawDts;
            if (audioIndex >= 0)
            {
                recAudioBaseDts_ = av_rescale_q(rawDts, inStream->time_base, pFormateCtx_->streams[audioIndex]->time_base);
            }
        }
        else
        {
            recAudioBaseDts_ = rawDts;
        }
    }

    const int64_t baseDts = isVideo ? recVideoBaseDts_ : recAudioBaseDts_;
    int64_t relDts = (rawDts >= baseDts) ? (rawDts - baseDts) : 0;
    int64_t relPts = (rawPts >= baseDts) ? (rawPts - baseDts) : relDts;

    outPkt->stream_index = outIdx;
    outPkt->dts = av_rescale_q(relDts, inStream->time_base, outStream->time_base);
    outPkt->pts = av_rescale_q(relPts, inStream->time_base, outStream->time_base);
    outPkt->duration = av_rescale_q(outPkt->duration, inStream->time_base, outStream->time_base);
    outPkt->pos = -1;

    int64_t& lastDts = isVideo ? recLastVideoDts_ : recLastAudioDts_;
    if (lastDts != AV_NOPTS_VALUE && outPkt->dts <= lastDts)
    {
        outPkt->dts = lastDts + 1;
    }
    if (outPkt->pts < outPkt->dts)
    {
        outPkt->pts = outPkt->dts;
    }
    lastDts = outPkt->dts;

    if (av_interleaved_write_frame(recFmtCtx_, outPkt) == 0)
    {
        if (isVideo) ++recVideoPkts_;
        else ++recAudioPkts_;
    }
    av_packet_free(&outPkt);
}

void AVDEMuxer::CloseRecorderOnDemuxThread()
{
    if (!recFmtCtx_)
    {
        rec_active_.store(false);
        return;
    }

    av_write_trailer(recFmtCtx_);
    if (!(recFmtCtx_->oformat->flags & AVFMT_NOFILE))
    {
        avio_closep(&recFmtCtx_->pb);
    }
    avformat_free_context(recFmtCtx_);
    recFmtCtx_ = nullptr;
    recVideoOutIndex_ = -1;
    recAudioOutIndex_ = -1;
    rec_active_.store(false);

    qDebug() << "[Recorder] 客户端录像已保存:" << QString::fromStdString(recOpenPath_)
             << "videoPkts=" << recVideoPkts_ << "audioPkts=" << recAudioPkts_;
    recOpenPath_.clear();
}

bool AVDEMuxer::LoadIndexFile(const std::string& idxPath)
{
    idx_segments_.clear();
    idx_keyframes_.clear();
    idx_total_duration_ms_ = 0;

    std::ifstream ifs(idxPath);
    if (!ifs.is_open())
    {
        qWarning() << "[Demuxer] 无法打开分段索引文件:" << QString::fromStdString(idxPath);
        return false;
    }

    const std::string baseDir = ParentDirOf(idxPath);
    std::string line;
    while (std::getline(ifs, line))
    {
        if (line.empty() || line[0] == '#')
        {
            continue;
        }
        std::istringstream iss(line);
        std::string tag;
        if (!(iss >> tag))
        {
            continue;
        }
        if (tag == "TOTAL_DURATION_MS")
        {
            iss >> idx_total_duration_ms_;
        }
        else if (tag == "SEGMENT")
        {
            IdxSegment seg;
            std::string fileName;
            if (iss >> seg.index >> seg.start_ms >> seg.end_ms >> fileName)
            {
                const bool isAbs = (!fileName.empty() && (fileName[0] == '/' || fileName[0] == '\\')) ||
                                   (fileName.size() >= 2 && fileName[1] == ':');
                seg.file_path = isAbs ? fileName : (baseDir + fileName);
                idx_segments_.push_back(seg);
                if (seg.end_ms > idx_total_duration_ms_)
                {
                    idx_total_duration_ms_ = seg.end_ms;
                }
            }
        }
        else if (tag == "KF")
        {
            IdxKeyframe kf;
            if (iss >> kf.seg_index >> kf.global_ts_ms >> kf.seg_ts_ms >> kf.file_offset)
            {
                idx_keyframes_.push_back(kf);
            }
        }
    }

    if (idx_segments_.empty())
    {
        qWarning() << "[Demuxer] 索引文件无有效分段:" << QString::fromStdString(idxPath);
        return false;
    }

    qDebug() << "[Demuxer] 加载 .idx 分段索引成功:" << QString::fromStdString(idxPath)
             << "segments=" << static_cast<int>(idx_segments_.size())
             << "keyframes=" << static_cast<int>(idx_keyframes_.size())
             << "totalMs=" << idx_total_duration_ms_;
    return true;
}

void AVDEMuxer::FlushDecodersAndQueues()
{
    if (h264Decoder_)
    {
        h264Decoder_->Flush();
    }
    if (aacDecoder_)
    {
        aacDecoder_->Flush();
    }
    if (avContext_)
    {
        avContext_->video_queue_.clear();
        avContext_->audio_queue_.clear();
    }
}

bool AVDEMuxer::OpenInputFileOnDemuxThread(const std::string& filePath, bool isLiveStream, bool initDecoders)
{
    if (pFormateCtx_)
    {
        avformat_close_input(&pFormateCtx_);
        pFormateCtx_ = nullptr;
    }
    pFormateCtx_ = avformat_alloc_context();
    if (!pFormateCtx_)
    {
        return false;
    }
    pFormateCtx_->interrupt_callback.callback = InterruptFouction;
    pFormateCtx_->interrupt_callback.opaque = this;

    if (avDict_)
    {
        av_dict_free(&avDict_);
    }

    if (isLiveStream)
    {
        // 低延迟实时流探流配置：注意不能启用 AVFMT_FLAG_NOBUFFER，
        // 否则 avformat_find_stream_info 会丢弃服务端 GOP 缓存下发的首个 IDR，
        // 导致解码器报 Missing reference picture 并被迫等待下一个关键帧。
        av_dict_set(&avDict_, "rw_timeout", "3000000", 0);
        av_dict_set(&avDict_, "flags", "low_delay", 0);
        av_dict_set(&avDict_, "probesize", "65536", 0);
        av_dict_set(&avDict_, "analyzeduration", "500000", 0);
        pFormateCtx_->probesize = 65536;
        pFormateCtx_->max_analyze_duration = 500000;
        pFormateCtx_->max_ts_probe = 25;
        pFormateCtx_->flags |= AVFMT_FLAG_DISCARD_CORRUPT;
    }

    if (avformat_open_input(&pFormateCtx_, filePath.c_str(), nullptr, &avDict_) != 0)
    {
        qWarning() << "[Demuxer] avformat_open_input 失败:" << QString::fromStdString(filePath);
        return false;
    }
    if (avformat_find_stream_info(pFormateCtx_, nullptr) < 0)
    {
        qWarning() << "[Demuxer] avformat_find_stream_info 失败:" << QString::fromStdString(filePath);
        return false;
    }

    videoIndex = -1;
    audioIndex = -1;
    for (unsigned int i = 0; i < pFormateCtx_->nb_streams; i++)
    {
        AVStream* st = pFormateCtx_->streams[i];
        if (st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && videoIndex < 0)
        {
            videoIndex = static_cast<int>(i);
            avContext_->video_src_timebase = st->time_base;
            if (!idx_mode_)
            {
                if (st->duration != AV_NOPTS_VALUE && st->duration > 0)
                {
                    avContext_->videoDuration = st->duration * av_q2d(st->time_base);
                }
                else if (pFormateCtx_->duration != AV_NOPTS_VALUE && pFormateCtx_->duration > 0)
                {
                    avContext_->videoDuration = static_cast<double>(pFormateCtx_->duration) / AV_TIME_BASE;
                }
            }
        }
        else if (st->codecpar->codec_type == AVMEDIA_TYPE_AUDIO && audioIndex < 0)
        {
            audioIndex = static_cast<int>(i);
            avContext_->audio_src_timebase = st->time_base;
            if (!idx_mode_)
            {
                if (st->duration != AV_NOPTS_VALUE && st->duration > 0)
                {
                    avContext_->audioDuration = st->duration * av_q2d(st->time_base);
                }
                else if (pFormateCtx_->duration != AV_NOPTS_VALUE && pFormateCtx_->duration > 0)
                {
                    avContext_->audioDuration = static_cast<double>(pFormateCtx_->duration) / AV_TIME_BASE;
                }
            }
        }
    }

    if (initDecoders)
    {
        if (videoIndex != -1 && h264Decoder_)
        {
            if (h264Decoder_->Open(pFormateCtx_->streams[videoIndex]->codecpar) != 0)
            {
                h264Decoder_.reset();
                h264Decoder_ = nullptr;
                return false;
            }
        }
        if (audioIndex != -1 && aacDecoder_)
        {
            if (aacDecoder_->Open(pFormateCtx_->streams[audioIndex]->codecpar) != 0)
            {
                aacDecoder_.reset();
                aacDecoder_ = nullptr;
                return false;
            }
        }
    }

    return true;
}

void AVDEMuxer::PerformSeekOnDemuxThread(double targetSec)
{
    if (!pFormateCtx_ || avContext_->is_live_stream.load())
    {
        return;
    }

    const double maxDur = (avContext_->videoDuration > 0.0) ? avContext_->videoDuration : avContext_->audioDuration;
    if (maxDur > 0.0 && targetSec > maxDur)
    {
        targetSec = maxDur;
    }
    if (targetSec < 0.0)
    {
        targetSec = 0.0;
    }

    if (idx_mode_ && !idx_segments_.empty())
    {
        const int64_t targetMs = static_cast<int64_t>(targetSec * 1000.0);
        int targetSeg = 0;
        int64_t segSeekMs = 0;
        int64_t matchedKfGlobalMs = 0;
        int64_t matchedKfOffset = 0;

        if (!idx_keyframes_.empty())
        {
            size_t chosen = 0;
            for (size_t i = 0; i < idx_keyframes_.size(); ++i)
            {
                if (idx_keyframes_[i].global_ts_ms <= targetMs)
                {
                    chosen = i;
                }
                else
                {
                    break;
                }
            }
            targetSeg = idx_keyframes_[chosen].seg_index;
            segSeekMs = idx_keyframes_[chosen].seg_ts_ms;
            matchedKfGlobalMs = idx_keyframes_[chosen].global_ts_ms;
            matchedKfOffset = idx_keyframes_[chosen].file_offset;
        }
        else
        {
            for (size_t i = 0; i < idx_segments_.size(); ++i)
            {
                if (targetMs >= idx_segments_[i].start_ms)
                {
                    targetSeg = static_cast<int>(i);
                    segSeekMs = targetMs - idx_segments_[i].start_ms;
                }
            }
        }

        if (targetSeg < 0 || targetSeg >= static_cast<int>(idx_segments_.size()))
        {
            targetSeg = 0;
        }

        if (targetSeg != current_seg_idx_)
        {
            if (OpenInputFileOnDemuxThread(idx_segments_[targetSeg].file_path, false, false))
            {
                current_seg_idx_ = targetSeg;
                avContext_->current_segment.store(current_seg_idx_);
            }
        }

        if (pFormateCtx_ && videoIndex >= 0)
        {
            AVStream* st = pFormateCtx_->streams[videoIndex];
            const int64_t seekTs = av_rescale_q(segSeekMs, AVRational{1, 1000}, st->time_base);
            int sret = av_seek_frame(pFormateCtx_, videoIndex, seekTs, AVSEEK_FLAG_BACKWARD);
            if (sret < 0)
            {
                av_seek_frame(pFormateCtx_, videoIndex, 0, AVSEEK_FLAG_BACKWARD);
            }
        }

        FlushDecodersAndQueues();
        avContext_->demux_eof.store(false);
        avContext_->seek_generation.fetch_add(1);

        qDebug().noquote() << QString("[Demuxer] .idx Seek target=%1s -> seg=%2/%3 kf_global=%4ms seg_ts=%5ms offset=%6")
            .arg(targetSec, 0, 'f', 2)
            .arg(current_seg_idx_)
            .arg(static_cast<int>(idx_segments_.size()))
            .arg(matchedKfGlobalMs)
            .arg(segSeekMs)
            .arg(matchedKfOffset);
        return;
    }

    // 单文件模式（.flv / .mp4 等）：按最近关键帧向后定位
    int seekStreamIdx = (videoIndex >= 0) ? videoIndex : audioIndex;
    int sret = -1;
    if (seekStreamIdx >= 0)
    {
        AVStream* st = pFormateCtx_->streams[seekStreamIdx];
        const int64_t seekTs = static_cast<int64_t>(targetSec / av_q2d(st->time_base));
        sret = av_seek_frame(pFormateCtx_, seekStreamIdx, seekTs, AVSEEK_FLAG_BACKWARD);
        if (sret < 0)
        {
            sret = avformat_seek_file(pFormateCtx_, seekStreamIdx, 0, seekTs, seekTs, AVSEEK_FLAG_BACKWARD);
        }
    }
    else
    {
        const int64_t seekTs = static_cast<int64_t>(targetSec * AV_TIME_BASE);
        sret = av_seek_frame(pFormateCtx_, -1, seekTs, AVSEEK_FLAG_BACKWARD);
    }

    FlushDecodersAndQueues();
    avContext_->demux_eof.store(false);
    avContext_->seek_generation.fetch_add(1);

    qDebug().noquote() << QString("[Demuxer] File Seek target=%1s ret=%2")
        .arg(targetSec, 0, 'f', 2)
        .arg(sret);
}

void AVDEMuxer::FetchStream(const std::string &path)
{
    bool ret = FetchStreamInfo(path);
    if (streamCb_)
    {
        streamCb_(ret);
    }
    if (!ret)
    {
        if (avContext_->is_live_stream.load())
        {
            avContext_->live_stream_ended.store(true);
        }
        return;
    }

    AVPacketPtr packet = nullptr;
    while (!quit_ && pFormateCtx_)
    {
        SyncRecorderStateOnDemuxThread();

        // 优先处理外部 Seek 请求（即使处于本地回放 EOF 空闲等待状态也可立即响应）
        bool doSeek = false;
        double targetSec = 0.0;
        {
            std::lock_guard<std::mutex> lock(seek_mutex_);
            if (seek_requested_)
            {
                seek_requested_ = false;
                targetSec = seek_target_sec_;
                doSeek = true;
            }
        }
        if (doSeek)
        {
            PerformSeekOnDemuxThread(targetSec);
            continue;
        }

        // 本地回放到达文件末尾时保活等待新的 Seek 请求或关闭信号
        if (!avContext_->is_live_stream.load() && avContext_->demux_eof.load())
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
            continue;
        }

        // 本地录像回放时对解封装做背压（同时检查解码输入包队列与解码输出帧队列），避免丢帧或爆内存
        if (!avContext_->is_live_stream.load() &&
            ((h264Decoder_ && h264Decoder_->isFull()) || avContext_->video_queue_.size() > 20))
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }

        packet = AVPacketPtr(av_packet_alloc(), [](AVPacket* p) { av_packet_free(&p); });
        int r = av_read_frame(pFormateCtx_, packet.get());
        if (r == 0)
        {
            if (recFmtCtx_)
            {
                WriteRecorderPacket(packet.get());
            }

            // .idx 多段录像模式下，把本段局部时间戳平移到全局时间轴
            if (idx_mode_ && current_seg_idx_ >= 0 &&
                current_seg_idx_ < static_cast<int>(idx_segments_.size()))
            {
                const int64_t segStartMs = idx_segments_[current_seg_idx_].start_ms;
                if (segStartMs > 0 && packet->stream_index >= 0 &&
                    static_cast<unsigned int>(packet->stream_index) < pFormateCtx_->nb_streams)
                {
                    AVStream* st = pFormateCtx_->streams[packet->stream_index];
                    const int64_t offsetTs = av_rescale_q(segStartMs, AVRational{1, 1000}, st->time_base);
                    if (packet->pts != AV_NOPTS_VALUE)
                    {
                        packet->pts += offsetTs;
                    }
                    if (packet->dts != AV_NOPTS_VALUE)
                    {
                        packet->dts += offsetTs;
                    }
                }
            }

            if (packet->stream_index == videoIndex && h264Decoder_)
            {
                h264Decoder_->put_packet(packet);
            }
            else if (packet->stream_index == audioIndex && aacDecoder_)
            {
                aacDecoder_->put_packet(packet);
            }
            else
            {
                av_packet_unref(packet.get());
            }
        }
        else
        {
            av_packet_unref(packet.get());

            // .idx 分段模式：自动无缝切换到下一分段
            if (idx_mode_ && (current_seg_idx_ + 1) < static_cast<int>(idx_segments_.size()))
            {
                const int nextSeg = current_seg_idx_ + 1;
                qDebug() << "[Demuxer] 分段" << current_seg_idx_ << "播放结束，自动切换至分段" << nextSeg;
                if (OpenInputFileOnDemuxThread(idx_segments_[nextSeg].file_path, false, false))
                {
                    current_seg_idx_ = nextSeg;
                    avContext_->current_segment.store(current_seg_idx_);
                    continue;
                }
            }

            avContext_->demux_eof.store(true);
            if (avContext_->is_live_stream.load())
            {
                if (!quit_)
                {
                    qWarning() << "[Demuxer] 实时流中断/收到结束通知 r=" << r;
                    avContext_->live_stream_ended.store(true);
                }
                break;
            }
        }
    }

    CloseRecorderOnDemuxThread();
}

bool AVDEMuxer::FetchStreamInfo(const std::string &path)
{
    const bool isLiveStream =
        (path.rfind("rtmp://", 0) == 0) ||
        (path.rfind("rtsp://", 0) == 0) ||
        (path.rfind("http://", 0) == 0) ||
        (path.rfind("https://", 0) == 0);

    avContext_->is_live_stream.store(isLiveStream);
    avContext_->demux_eof.store(false);
    avContext_->live_stream_ended.store(false);
    avContext_->videoDuration = 0.0;
    avContext_->audioDuration = 0.0;
    avContext_->segment_count.store(0);
    avContext_->current_segment.store(0);
    idx_mode_ = false;
    current_seg_idx_ = 0;

    if (!isLiveStream && EndsWithCaseInsensitive(path, ".idx"))
    {
        if (!LoadIndexFile(path))
        {
            return false;
        }
        idx_mode_ = true;
        current_seg_idx_ = 0;
        avContext_->videoDuration = static_cast<double>(idx_total_duration_ms_) / 1000.0;
        avContext_->segment_count.store(static_cast<int>(idx_segments_.size()));
        avContext_->current_segment.store(0);
        return OpenInputFileOnDemuxThread(idx_segments_[0].file_path, false, true);
    }

    return OpenInputFileOnDemuxThread(path, isLiveStream, true);
}

double AVDEMuxer::audioDuration()
{
    return avContext_->audioDuration;
}

double AVDEMuxer::videoDuration()
{
    return avContext_->videoDuration;
}

int AVDEMuxer::InterruptFouction(void *arg)
{
    AVDEMuxer* thiz = static_cast<AVDEMuxer*>(arg);
    return thiz->quit_ ? 1 : 0;
}
