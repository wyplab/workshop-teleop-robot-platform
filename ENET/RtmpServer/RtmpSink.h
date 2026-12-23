#ifndef _RTMPSINK_H_
#define _RTMPSINK_H_
#include <cstdint>
#include <memory>
#include "amf.h"

class RtmpSink
{
public:
    RtmpSink(){}
    // 虚析构函数，确保派生类析构时正确释放资源
    virtual ~RtmpSink(){}

    // 发送元数据（可选实现，默认返回true）
    //发送消息，通知后面的数据为元数据
    virtual bool SendMetaData(AmfObjects metaData) {return true;}

    // 发送媒体数据（纯虚函数，派生类必须实现
    virtual bool SendMediaData(uint8_t type,uint64_t timestamp,std::shared_ptr<char> playload,uint32_t playload_size) = 0; //纯虚函数
    // 角色与状态判断（默认返回false，派生类根据自身角色重写）
    virtual bool IsPlayer() {return false;}   // 是否为观众
    virtual bool IsPublisher() {return false;} // 是否为主播
    virtual bool IsPlaying() {return false;}  // 是否正在播放
    virtual bool IsPublishing() {return false;}  // 是否正在推流

    // 推流端切换/重连时，重置已接入观众的播放状态，使其能重新接收新流头与关键帧
    virtual void ResetPlaybackState() {}

    // 推流端主动停推或异常断开时，逐个向在线观众发送 NetStream.Play.UnpublishNotify 收尾通知
    virtual void SendUnpublishNotify() {}

    // 获取唯一标识（纯虚函数，派生类必须实现，通常返回连接的socket描述符）
    virtual uint32_t GetId() = 0;

};
#endif