// 分两次编译，分别链接项目里的发布端和服务端实现。只用本地 socketpair。
#include "RtmpChunk.h"
#include "RtmpHandshake.h"
#include "amf.h"
#include <sys/socket.h>
#include <unistd.h>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>
using Bytes = std::string;
void check(bool v, const char* what) { if (!v) throw std::runtime_error(what); }
Bytes b(std::initializer_list<int> xs) {
    Bytes out;
    for (int x: xs) out.push_back(static_cast<char>(x));
    return out;
}
struct Feed {
    int fd[2];
    BufferReader in;
    Feed() { check(socketpair(AF_UNIX, SOCK_STREAM, 0, fd)==0,"socketpair"); }
    ~Feed() { close(fd[0]); close(fd[1]); }
    void put(const Bytes& s) {
        size_t i = 0;
        while (i < s.size()) {
            auto n = write(fd[0],s.data()+i,s.size()-i);
            check(n>0,"write"); i+=n;
        }
        size_t left=s.size();
        while (left) {
            int n=in.Read(fd[1]);
            check(n>0 && size_t(n)<=left,"read"); left-=n;
        }
    }
};
void handshake() {
    RtmpHandshake c(RtmpHandshake::HANDSHAKE_S0S1S2),s(RtmpHandshake::HANDSHAKE_C0C1);
    Feed f;
    char a[4096],r[4096];
    check(c.BuildC0C1(a,sizeof a)==1537,"C0C1");
    f.put(Bytes(a,1536));
    check(s.Parse(f.in,r,sizeof r)==0 && f.in.ReadableBytes()==1536,"partial");
    f.put(Bytes(a+1536,1));
    check(s.Parse(f.in,r,sizeof r)==3073 && !memcmp(r+1537,a+1,1536),"S2");
    f.put(Bytes(r,3073));
    check(c.Parse(f.in,a,sizeof a)==1536 && !memcmp(a,r+1,1536) && c.IsCompleted(),"C2");
    f.put(Bytes(a,1536)+"next");
    check(s.Parse(f.in,r,sizeof r)==0 && s.IsCompleted() && f.in.ReadableBytes()==4
          && !memcmp(f.in.Peek(),"next",4),"tail");
    std::cout<<"handshake 1537/3073/1536 tail=4\n";
}
void command() {
    AmfEncoder enc;
    AmfObjects empty;
    enc.encodeString("publish",7); enc.encodeNumber(3); enc.encodeObjects(empty);
    enc.encodeString("ros01",5);
    Bytes bytes(enc.data().get(),enc.size());
    check(bytes==b({2,0,7})+"publish"+b({0,0x40,8,0,0,0,0,0,0,5,2,0,5})+"ros01","AMF bytes");
    AmfDecoder dec; dec.reset();
    int used=dec.decode(bytes.data(),bytes.size(),1);
    check(used==10 && dec.getString()=="publish","method");
    check(dec.decode(bytes.data()+used,bytes.size()-used,3)==18 && dec.getString()=="ros01","args");
    std::cout<<"AMF0 publish bytes="<<bytes.size()<<"\n";
}
Bytes pack(int csid, uint32_t stamp, const Bytes& body, int limit) {
    RtmpChunk tx; tx.SetOutChunkSize(limit);
    RtmpMessage m;
    m.type_id=9; m.stream_id=1; m._timestamp=stamp; m.lenght=body.size();
    m.playload.reset(new char[body.size()],std::default_delete<char[]>());
    memcpy(m.playload.get(),body.data(),body.size());
    char buf[12000];
    int n=tx.CreateChunk(csid,m,buf,sizeof buf);
    check(n>0,"pack");
    return Bytes(buf,n);
}
std::vector<RtmpMessage> unpack(const Bytes& wire,int limit,bool split) {
    Feed f; RtmpChunk rx; rx.SetInChunkSize(limit);
    std::vector<RtmpMessage> out;
    for (size_t i=0;i<wire.size();i+=split?1:wire.size()) {
        f.put(wire.substr(i,split?1:wire.size()));
        while (f.in.ReadableBytes()) {
            RtmpMessage m;
            auto before=f.in.ReadableBytes();
            int n=rx.Parse(f.in,m);
            check(n>=0 && f.in.ReadableBytes()+n==before,"cursor");
            if (!n) break;
            if (m.IsCompleted()) out.push_back(m);
        }
    }
    check(!f.in.ReadableBytes(),"leftover");
    return out;
}
void chunks() {
    // 压缩头由手工字节给出，不能仅靠同一份 CreateChunk 往返测试。
    Bytes first=b({5,0,0,100,0,0,1,9,1,0,0,0})+"A";
    Bytes seq=first+b({0x45,0,0,40,0,0,2,9})+"BC"+b({0x85,0,0,30})+"DE"+b({0xc5})+"FG";
    for (bool split: {true,false}) {
        auto v=unpack(seq,128,split);
        check(v.size()==4,"count");
        const uint64_t times[]={100,140,170,200};
        const char* bodies[]={"A","BC","DE","FG"};
        for(int i=0;i<4;i++) check(v[i]._timestamp==times[i] && v[i].type_id==9 &&
            v[i].stream_id==1 && Bytes(v[i].playload.get(),v[i].lenght)==bodies[i],"delta or payload");
    }
    std::cout<<"fmt 0/1/2/3 ms=100,140,170,200 split+joined PASS\n";
    auto a=pack(5,80,"ABCDEFGHIJ",4);
    check(a==b({5,0,0,80,0,0,10,9,1,0,0,0})+"ABCD"+b({197})+"EFGH"+b({197})+"IJ","wire");
    auto v=unpack(a.substr(0,16)+pack(6,120,"Z",4)+a.substr(16),4,true);
    check(v.size()==2 && v[0].csid==6 && v[1].csid==5 && v[1]._timestamp==80 &&
          Bytes(v[1].playload.get(),10)=="ABCDEFGHIJ","interleave");
    auto large=pack(5,80,Bytes(9000,'Q'),4096);
    check(large.size()==9014 && unpack(large,4096,false).size()==1,"9000");
    for (int csid:{5,64,319,320})
        for (uint32_t t:{0xfffffeU,0xffffffU,0x1000000U}) {
            auto wire=pack(csid,t,"ABCDEFGHIJ",4);
            auto m=unpack(wire,4,true);
            check(m.size()==1 && m[0]._timestamp==t && m[0].csid==uint32_t(csid)
                  && Bytes(m[0].playload.get(),10)=="ABCDEFGHIJ","extended");
        }
    std::cout<<"interleave 6,5 wire=9014 extended=12 PASS\n";
    auto edge=unpack(first+b({0xc5})+"B",128,true);
    check(edge.size()==2,"edge count");
    std::cout<<"fmt0 then NEW fmt3 observed="<<edge[1]._timestamp<<" spec=200 "
             <<(edge[1]._timestamp==200?"MATCH":"DIFF")<<"\n";
}
int main() {
    try { handshake(); command(); chunks(); }
    catch (const std::exception& e) { std::cerr<<e.what()<<"\n"; return 1; }
}
