#include <QApplication>
#include <QSurfaceFormat>
#include <QOpenGLContext>
#include "OpenGLRender.h"
#include "PlaybackHealth.h"
#include <cstdio>
#include <cstdlib>
#define REQUIRE(c) do { if (!(c)) { fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#c); exit(1); } } while(0)

void healthTest(){
    PlaybackHealth a,b;
    a.begin(0); b.begin(0);
    REQUIRE(!a.check(4999,false) && a.check(5000,false) && !a.check(5001,false));
    REQUIRE(b.drawn(100) && !b.check(2099,false) && b.check(2100,false));
    for(int delay: {250,500,1000,2000,4000,4000}){
        auto now=a.last+5000;
        a.cooldown(now);
        REQUIRE(!a.due(now+delay-1) && a.due(now+delay));
        a.begin(a.retry);
        REQUIRE(a.check(a.start+5000,false));
    }
    a.begin(a.last+6000);
    REQUIRE(a.drawn(a.start+1) && !a.drawn(a.start+2) && a.failures==0);
    REQUIRE(a.check(a.start+3,true));
    a.cooldown(a.start+3);
    REQUIRE(a.retry==a.start+253 && b.state==PlaybackHealth::Failed);
    puts("HEALTH PASS");
}

AVFramePtr sample(int w,int h){
    AVFramePtr f(av_frame_alloc(),[](AVFrame* p){av_frame_free(&p);});
    f->width=w; f->height=h; f->format=AV_PIX_FMT_YUV420P;
    REQUIRE(av_frame_get_buffer(f.get(),32)==0);
    printf("%dx%d strides %d %d %d\n",w,h,f->linesize[0],f->linesize[1],f->linesize[2]);
    for(int i=0;i<3;i++){
        int rows=i?h/2:h, cols=i?w/2:w;
        for(int y=0;y<rows;y++){
            auto p=f->data[i]+y*f->linesize[i];
            memset(p,0,f->linesize[i]);
            int value=i==0?128:(i==1?64:192);
            memset(p,y<rows/2?value:255-value,cols);
        }
    }
    return f;
}

struct Tile:OpenGLRender {
    using OpenGLRender::clearVideo;
    bool hasPending() const { return pendingDraw_; }
};
void pixel(const QImage& im,double x,double y,int r,int g,int b){
    auto p=im.pixelColor(int(im.width()*x),int(im.height()*y));
    printf("pixel %.2f %.2f -> %d %d %d\n",x,y,p.red(),p.green(),p.blue());
    REQUIRE(abs(p.red()-r)<=2 && abs(p.green()-g)<=2 && abs(p.blue()-b)<=2);
}
int main(int argc,char** argv){
    setbuf(stdout,nullptr);
    healthTest();
    QSurfaceFormat fmt;
    fmt.setVersion(3,3); fmt.setProfile(QSurfaceFormat::CoreProfile);
    QSurfaceFormat::setDefaultFormat(fmt);
    QApplication app(argc,argv);
    int count=0;
    Tile t;
    QObject::connect(&t,&OpenGLRender::videoDrawn,[&](){++count;});
    t.setAttribute(Qt::WA_DontShowOnScreen);
    t.resize(640,480); t.show(); app.processEvents();
    REQUIRE(t.isValid());
    auto f=t.context()->format();
    printf("GL %d.%d DPR %.2f\n",f.majorVersion(),f.minorVersion(),t.devicePixelRatioF());
    t.Repaint(sample(322,180));
    auto img=t.grabFramebuffer();
    REQUIRE(count==1 && !img.isNull());
    pixel(img,.5,.04,0,0,0);
    pixel(img,.5,.3,202,116,0);
    pixel(img,.5,.7,53,139,255);
    t.grabFramebuffer();
    REQUIRE(count==1);
    t.Repaint(sample(320,240));
    t.Repaint(sample(320,240));
    img=t.grabFramebuffer();
    REQUIRE(count==2);
    pixel(img,.5,.04,202,116,0);
    t.clearVideo();
    pixel(t.grabFramebuffer(),.5,.3,0,0,0);
    REQUIRE(count==2);
    Tile other;
    other.setAttribute(Qt::WA_DontShowOnScreen);
    other.resize(640,480); other.show(); app.processEvents();
    REQUIRE(other.isValid());
    t.hide();
    t.Repaint(sample(320,240));
    other.Repaint(sample(322,180));
    pixel(other.grabFramebuffer(),.5,.04,0,0,0);
    app.processEvents();
    printf("hidden count %d pending %d\n",count,int(t.hasPending()));
    t.show(); app.processEvents();
    pixel(t.grabFramebuffer(),.5,.04,202,116,0);
    REQUIRE(count==3);
    puts("RENDER13 PASS");
}
