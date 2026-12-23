#pragma once
// Independent receive-only Qt viewer. FFmpeg handles RTMP/H.264 decoding.
// A fresh process per attempt prevents old partial frames crossing reconnects.
#include <QApplication>
#include <QElapsedTimer>
#include <QImage>
#include <QLabel>
#include <QPixmap>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <cstdio>
#include <algorithm>

class TeleopPreview final : public QLabel {
    static constexpr int Width=320, Height=180, FrameSize=Width*Height*3;
    const QString url, decoder;
    const bool probe;
    QProcess stream;
    QTimer retry, deadline;
    QElapsedTimer clock;
    QByteArray pending;
    int attempt=0, delay=250, frames=0, firstSession=0;
    bool stale=true, closing=false;
public:
    TeleopPreview(QString address, QString binary, bool checking)
        : url(address), decoder(binary), probe(checking) {
        setWindowTitle("Teleop | RTMP monitor");
        setFixedSize(Width,Height);
        setAlignment(Qt::AlignCenter);
        retry.setSingleShot(true);
        deadline.setSingleShot(true);
        connect(&retry,&QTimer::timeout,this,[this] { openStream(); });
        connect(&deadline,&QTimer::timeout,this,[this] { lost(); });
        connect(&stream,&QProcess::readyReadStandardOutput,this,[this] { receive(); });
        connect(&stream,&QProcess::readyReadStandardError,this,[this] {
            stream.readAllStandardError(); // drain, never print source URLs
        });
        connect(&stream,&QProcess::finished,this,[this](int,QProcess::ExitStatus) { lost(); });
        connect(&stream,&QProcess::errorOccurred,this,[this](QProcess::ProcessError err) {
            if(err==QProcess::FailedToStart) { closing=true; QCoreApplication::exit(3); }
        });
        if(probe) QTimer::singleShot(35000,this,[]{QCoreApplication::exit(4);});
        clock.start();
        retry.start(0);
    }
    ~TeleopPreview() override {
        closing=true;
        retry.stop(); deadline.stop();
        if(stream.state()!=QProcess::NotRunning) { stream.kill(); stream.waitForFinished(3000); }
    }
private:
    void openStream() {
        if(closing || stream.state()!=QProcess::NotRunning) return;
        ++attempt;
        pending.clear(); frames=0; stale=false;
        setText("Connecting...");
        stream.start(decoder,{"-nostdin","-hide_banner","-loglevel","error","-rw_timeout","4000000",
            "-analyzeduration","300000","-threads","1","-i",url,"-map","0:v:0","-an","-vf",
            "scale=320:180:force_original_aspect_ratio=decrease,pad=320:180:(ow-iw)/2:(oh-ih)/2",
            "-pix_fmt","rgb24","-fps_mode","passthrough","-threads","1","-f","rawvideo","pipe:1"});
        deadline.start(7500);
    }
    void lost() {
        if(closing) return;
        if(!stale) {
            stale=true;
            deadline.stop();
            pending.clear();
            clear();
            setText("Disconnected - retrying...");
            std::printf("OFFLINE attempt=%d ms=%lld\n",attempt,(long long)clock.elapsed());
        }
        if(stream.state()!=QProcess::NotRunning) {stream.kill();return;}
        if(!retry.isActive()) {retry.start(delay);delay=std::min(4000,delay*2);}
    }
    void receive() {
        const QByteArray bytes=stream.readAllStandardOutput();
        if(stale || closing) return;
        pending.append(bytes);
        const qsizetype count=pending.size()/FrameSize;
        if(!count) return;
        // Copy only the newest complete frame before recycling the pipe buffer.
        const auto *rgb=reinterpret_cast<const uchar*>(pending.constData()+(count-1)*FrameSize);
        QImage image(rgb,Width,Height,Width*3,QImage::Format_RGB888);
        setPixmap(QPixmap::fromImage(image.copy()));
        pending.remove(0,count*FrameSize);
        delay=250; deadline.start(2500);
        if(++frames==1) std::printf("FIRST attempt=%d ms=%lld\n",attempt,(long long)clock.elapsed());
        if(!probe || frames<3) return;
        const auto rendered=grab().toImage();
        const auto c=rendered.pixelColor(rendered.width()/2,rendered.height()/2);
        if(!firstSession && c.red()>180 && c.blue()<60) {
            firstSession=attempt;
            std::printf("RENDER RED attempt=%d rgb=%d,%d,%d\n",attempt,c.red(),c.green(),c.blue());
        } else if(firstSession && attempt>firstSession && c.blue()>180 && c.red()<60) {
            std::printf("RENDER BLUE attempt=%d rgb=%d,%d,%d\n",attempt,c.red(),c.green(),c.blue());
            std::puts("QT RECOVERY PASS");
            closing=true;
            QCoreApplication::exit(0);
        }
    }
};

inline int runLocalPreview(const QString& address,bool probe=false) {
    const QUrl url(address,QUrl::StrictMode);
    auto binary=QStandardPaths::findExecutable("ffmpeg");
    if(binary.isEmpty() || !url.isValid() || url.scheme()!="rtmp" || url.host()!="127.0.0.1"
        || !url.userInfo().isEmpty() || url.path().size()<2) return 2;
    TeleopPreview view(address,binary,probe);
    view.show();
    return QApplication::exec();
}
