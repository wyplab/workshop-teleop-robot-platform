#include "H264_Decoder.h"
#include "VideoConvert.h"
#include <QDebug>

H264_Decoder::H264_Decoder(AVContext *ac, QObject *parent)
    :QThread(parent)
    ,avContext_(ac)
{
    videoConver_.reset(new VideoConverter());
    yuv_frame_ = AVFramePtr(av_frame_alloc(),[](AVFrame* p){av_frame_free(&p);});
}

H264_Decoder::~H264_Decoder()
{
    Close();
}

int H264_Decoder::Open(const AVCodecParameters *codecParamer)
{
    if(is_initial_ || !codecParamer)
    {
        return -1;
    }

    //创建解码器
    codec_ = const_cast<AVCodec*>(avcodec_find_decoder(codecParamer->codec_id));
    if(!codec_)
    {
        return -1;
    }

    //创建解码器上下文
    codecCtx_ = avcodec_alloc_context3(codec_);
    if(!codecCtx_)
    {
        return -1;
    }

    //复制解码器参数到上下文
    if(avcodec_parameters_to_context(codecCtx_,codecParamer) < 0)
    {
        return -1;
    }

    //设置加速属性
    codecCtx_->flags |= AV_CODEC_FLAG2_FAST;

    //打开解码器
    if(avcodec_open2(codecCtx_,codec_,nullptr) != 0)
    {
        return -1;
    }

    //更新这个上下文
    avContext_->video_width = codecCtx_->width;
    avContext_->video_height = codecCtx_->height;
    avContext_->video_fmt = AV_PIX_FMT_YUV420P;

    //初始化视频转换器
    if(!videoConver_->Open(codecCtx_->width,codecCtx_->height,codecCtx_->pix_fmt,
                            codecCtx_->width,codecCtx_->height,AV_PIX_FMT_YUV420P))
    {
        return -1;
    }

    is_initial_ = true;
    quit_ = false;
    //开始解码
    start();
    return 0;
}

void H264_Decoder::Flush()
{
    std::lock_guard<std::mutex> lock(mutex_);
    video_queue_.clear();
    wait_keyframe_.store(true);
    if (codecCtx_)
    {
        avcodec_flush_buffers(codecCtx_);
    }
    if (avContext_)
    {
        avContext_->video_queue_.clear();
    }
}

void H264_Decoder::Close()
{
    quit_ = true;
    if(isRunning())
    {
        this->quit();
        this->wait();
    }
    if(videoConver_)
    {
        videoConver_->Close();
    }
}

void H264_Decoder::run()
{
    //解码线程
    AVPacketPtr pkt = nullptr;

    while(!quit_ && videoConver_)
    {
        if(!video_queue_.size())
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }

        if(!video_queue_.pop(pkt) || !pkt)
        {
            continue;
        }

        std::lock_guard<std::mutex> lock(mutex_);
        // 原来这里一旦 send 返回非 0 就 break，等于一个坏包把整个解码线程终止，
        // 之后画面就永久冻结。这里改成跳过这个包继续解码。
        int send_ret = avcodec_send_packet(codecCtx_,pkt.get());
        if(send_ret < 0 && send_ret != AVERROR(EAGAIN))
        {
            qWarning() << "H264 send_packet 失败:" << send_ret;
            continue;
        }

        int ret = 0;
        while(!quit_)
        {
            //开始接收frame
            ret = avcodec_receive_frame(codecCtx_,yuv_frame_.get());
            if(ret == AVERROR(EAGAIN) || ret == AVERROR_EOF)
            {
                break;
            }
            if(ret < 0)
            {
                qWarning() << "H264 receive_frame 失败:" << ret;
                break;
            }

            //转换视频帧
            AVFramePtr outFrame = nullptr;
            if(videoConver_->Convert(yuv_frame_,outFrame) && outFrame)
            {
                // 透传解码帧 PTS，供本地录像回放按原速节拍渲染
                outFrame->pts = (yuv_frame_->best_effort_timestamp != AV_NOPTS_VALUE)
                                    ? yuv_frame_->best_effort_timestamp
                                    : yuv_frame_->pts;
                //添加这个帧到帧队列
                avContext_->video_queue_.push(outFrame);
            }
        }
    }
}
