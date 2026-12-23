#include "RtmpPushManager.h"
#include "RobotFrameSource.h"
#include "ECloudAssistant.h"
#include "MainWgt.h"
#include "LoginWgt.h"
#include "RemoteWgt.h"
#include "TeleopController.h"
#include "GamepadInput.h"
#include <QApplication>
#include "Preview/TeleopPreview.h"
#include "AVPlayer.h"
#include <QRegularExpression>
#include <QSurfaceFormat>
#include <QStringList>
#include <QDateTime>
#include <QFile>
#include <QMutex>
#include <QMutexLocker>
#include <QTimer>
#include <QDebug>
#include <atomic>
#include <thread>
#include <chrono>
#include <vector>
#include "PullerWgt.h"
#include "MultiViewWgt.h"
#include "EventLoop.h"

// 把 qDebug/qWarning 落盘。
// Windows 的 GUI 子系统程序没有控制台，Qt 默认走 OutputDebugString，
// 只有挂了调试器才看得见；本地验证拉流链路时用它把日志收下来。
static QMutex g_logMutex;

static void FileLogHandler(QtMsgType type, const QMessageLogContext&, const QString& msg)
{
    static const char* kLevel[] = { "DEBUG", "WARN ", "ERROR", "FATAL", "INFO " };

    QMutexLocker locker(&g_logMutex);
    QFile f(QString::fromLocal8Bit(qgetenv("ECLOUD_LOG")));
    if (!f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text))
    {
        return;
    }
    const int idx = (type >= 0 && type <= QtInfoMsg) ? static_cast<int>(type) : 4;
    f.write(QDateTime::currentDateTime().toString("hh:mm:ss.zzz").toUtf8());
    f.write(" [");
    f.write(kLevel[idx]);
    f.write("] ");
    f.write(msg.toUtf8());
    f.write("\n");
}

static bool ParseHostPort(const QString& s, QString& host, uint16_t& port)
{
    const int idx = s.lastIndexOf(':');
    if (idx <= 0 || idx + 1 >= s.size())
    {
        return false;
    }
    host = s.left(idx);
    bool ok = false;
    const uint p = s.mid(idx + 1).toUInt(&ok);
    if (!ok || p == 0 || p > 65535)
    {
        return false;
    }
    port = static_cast<uint16_t>(p);
    return true;
}

int main(int argc, char *argv[])
{
    // OpenGLRender 用的是 QOpenGLFunctions_3_3_Core，
    // 必须在创建任何 QOpenGLWidget 之前把默认上下文版本定下来，
    // 否则拿到的可能是 2.0 上下文，initializeOpenGLFunctions() 直接失败，画面全黑。
    QSurfaceFormat fmt;
    fmt.setVersion(3, 3);
    fmt.setProfile(QSurfaceFormat::CoreProfile);
    fmt.setRenderableType(QSurfaceFormat::OpenGL);
    fmt.setSwapBehavior(QSurfaceFormat::DoubleBuffer);
    fmt.setDepthBufferSize(24);
    fmt.setStencilBufferSize(8);
    QSurfaceFormat::setDefaultFormat(fmt);

    if (!qEnvironmentVariableIsEmpty("ECLOUD_LOG"))
    {
        qInstallMessageHandler(FileLogHandler);
    }

    QApplication a(argc, argv);

    const QStringList args = a.arguments();
    // Receive-only mode. Do not create login, signalling or control sessions.
    if (args.size() > 1 && args.at(1) == "--preview-local") {
        if (args.size() != 3) return 2;
        return runLocalPreview(args.at(2));
    }
    // Exercise the real demux/decode/OpenGL path, with no signalling client.
    if(args.size()==3 && args[1]=="--check-gl") {
        const QString url=args[2];
        if(!QRegularExpression(R"(^rtmp://127\.0\.0\.1:[0-9]{1,5}/live/probe[a-f0-9]+$)").match(url).hasMatch())
            return 2;
        AVPlayer view(nullptr);
        view.setAttribute(Qt::WA_ShowWithoutActivating);
        view.resize(480,270);
        view.move(-15000,-15000);
        view.show();
        bool red=false, done=false;
        // An occluded test window is not necessarily repainted by the compositor.
        QTimer drive;
        QObject::connect(&drive,&QTimer::timeout,&view,[&]{if(view.isValid()) view.grabFramebuffer();});
        drive.start(80);
        qInfo()<<"GL context valid:"<<view.isValid();
        QObject::connect(&view,&OpenGLRender::videoDrawn,&view,[&]{
            QTimer::singleShot(0,&view,[&]{
                if(done) return;
                auto f=view.grabFramebuffer();
                if(f.isNull()) return;
                auto pixel=f.pixelColor(f.width()/2,f.height()/2);
                if(!red && pixel.red()>170 && pixel.blue()<70 && pixel.green()<70) {
                    qInfo()<<"RENDER RED"<<pixel; red=true;
                } else if(red && pixel.blue()>170 && pixel.red()<70 && pixel.green()<70) {
                    qInfo()<<"RENDER BLUE"<<pixel;
                    qInfo()<<"QT RECOVERY PASS"; done=true;
                    a.exit(0);
                }
            });
        });
        QTimer::singleShot(50,&view,[&]{view.OpenUrl(url);});
        QTimer::singleShot(45000,&a,[&]{a.exit(3);});
        return a.exec();
    }
    const int quitIdx = args.indexOf("--quit-after");
    if (quitIdx >= 0 && quitIdx + 1 < args.size())
    {
        const int ms = args.at(quitIdx + 1).toInt();
        if (ms > 0)
        {
            QTimer::singleShot(ms, &a, &QApplication::quit);
        }
    }

    QString recordPath;
    const int recordIdx = args.indexOf("--record");
    if (recordIdx >= 0 && recordIdx + 1 < args.size())
    {
        recordPath = args.at(recordIdx + 1);
    }

    // 调试入口 1：ECloudAssistant.exe --play <url|本地文件|.idx> [--record <out.flv|out.mp4>]
    //            [--seek <sec>] [--seek-after <ms> <sec>] [--speed <factor>] [--sim-render-lag <ms>]
    // 跳过登录和信令服务器，直接验证「解封装 → 解码 → 转 YUV → OpenGL 上屏」、Seek、倍速与录像回放。
    const int playIdx = args.indexOf("--play");
    if (playIdx >= 0 && playIdx + 1 < args.size())
    {
        EventLoop loop(2);
        PullerWgt w(&loop, nullptr);
        w.show();
        if (!recordPath.isEmpty())
        {
            w.StartRecording(recordPath);
        }
        const int speedIdx = args.indexOf("--speed");
        if (speedIdx >= 0 && speedIdx + 1 < args.size())
        {
            w.SetPlaybackSpeed(args.at(speedIdx + 1).toDouble());
        }
        const int lagIdx = args.indexOf("--sim-render-lag");
        if (lagIdx >= 0 && lagIdx + 1 < args.size() && w.Player())
        {
            w.Player()->SetSimRenderLagMs(args.at(lagIdx + 1).toInt());
        }
        w.Open(args.at(playIdx + 1));

        const int seekIdx = args.indexOf("--seek");
        if (seekIdx >= 0 && seekIdx + 1 < args.size())
        {
            const double sec = args.at(seekIdx + 1).toDouble();
            QTimer::singleShot(600, &w, [&w, sec]() {
                qDebug() << "[AutoTest] 执行起播 Seek ->" << sec << "s";
                w.Seek(sec);
            });
        }
        const int seekAfterIdx = args.indexOf("--seek-after");
        if (seekAfterIdx >= 0 && seekAfterIdx + 2 < args.size())
        {
            const int delayMs = args.at(seekAfterIdx + 1).toInt();
            const double sec = args.at(seekAfterIdx + 2).toDouble();
            QTimer::singleShot(delayMs, &w, [&w, sec]() {
                qDebug() << "[AutoTest] 执行延时 Seek ->" << sec << "s";
                w.Seek(sec);
            });
        }
        return a.exec();
    }

    // 调试入口 2：ECloudAssistant.exe --remote <sigIp:port> <robotCode> [--self <id>]
    //            [--drive <lin> <ang> <pan> <tilt>] [--estop-after <ms>] [--release-after <ms>]
    //            [--freeze-after <ms>] [--unfreeze-after <ms>]
    //            [--remote-record-after <ms>] [--remote-record-stop-after <ms>]
    //            [--gamepad-test] [--sim-render-lag <ms>] [--quit-after <ms>]
    // 跳过登录服务器，直连 SigServer 进行遥操作闭环与实时视频联调。
    const int remoteIdx = args.indexOf("--remote");
    if (remoteIdx >= 0 && remoteIdx + 2 < args.size())
    {
        QString host;
        uint16_t port = 0;
        if (!ParseHostPort(args.at(remoteIdx + 1), host, port))
        {
            qWarning() << "无效的 --remote 地址:" << args.at(remoteIdx + 1);
            return 1;
        }
        const QString targetCode = args.at(remoteIdx + 2);
        QString selfCode;
        const int selfIdx = args.indexOf("--self");
        if (selfIdx >= 0 && selfIdx + 1 < args.size())
        {
            selfCode = args.at(selfIdx + 1);
        }

        EventLoop loop(2);
        PullerWgt w(&loop, nullptr);
        w.show();
        if (!recordPath.isEmpty())
        {
            w.StartRecording(recordPath);
        }
        const int lagIdx = args.indexOf("--sim-render-lag");
        if (lagIdx >= 0 && lagIdx + 1 < args.size() && w.Player())
        {
            w.Player()->SetSimRenderLagMs(args.at(lagIdx + 1).toInt());
        }
        if (!w.Connect(host, port, targetCode, selfCode))
        {
            qWarning() << "连接信令服务器失败:" << host << port;
            return 2;
        }

        // 可选自动化测试动作（供端到端验证）
        TeleopController* ctrl = w.Player() ? w.Player()->GetTeleopController() : nullptr;
        const int driveIdx = args.indexOf("--drive");
        if (ctrl && driveIdx >= 0 && driveIdx + 4 < args.size())
        {
            const float lin = args.at(driveIdx + 1).toFloat();
            const float ang = args.at(driveIdx + 2).toFloat();
            const float pan = args.at(driveIdx + 3).toFloat();
            const float tilt = args.at(driveIdx + 4).toFloat();
            QTimer::singleShot(1200, &w, [ctrl, lin, ang, pan, tilt]() {
                qDebug() << "[AutoTest] 开始注入运动指令:" << lin << ang << pan << tilt;
                ctrl->SetOverride(lin, ang, pan, tilt);
            });
        }
        const int estopIdx = args.indexOf("--estop-after");
        if (ctrl && estopIdx >= 0 && estopIdx + 1 < args.size())
        {
            const int ms = args.at(estopIdx + 1).toInt();
            QTimer::singleShot(ms, &w, [ctrl]() {
                qDebug() << "[AutoTest] 触发 ESTOP";
                ctrl->TriggerEstop();
            });
        }
        const int releaseIdx = args.indexOf("--release-after");
        if (ctrl && releaseIdx >= 0 && releaseIdx + 1 < args.size())
        {
            const int ms = args.at(releaseIdx + 1).toInt();
            QTimer::singleShot(ms, &w, [ctrl]() {
                qDebug() << "[AutoTest] 解除 ESTOP";
                ctrl->ReleaseEstop();
            });
        }
        const int freezeIdx = args.indexOf("--freeze-after");
        if (ctrl && freezeIdx >= 0 && freezeIdx + 1 < args.size())
        {
            const int ms = args.at(freezeIdx + 1).toInt();
            QTimer::singleShot(ms, &w, [ctrl]() {
                qDebug() << "[AutoTest] 暂停 50Hz 指令流（验证看门狗）";
                ctrl->SetPaused(true);
            });
        }
        const int unfreezeIdx = args.indexOf("--unfreeze-after");
        if (ctrl && unfreezeIdx >= 0 && unfreezeIdx + 1 < args.size())
        {
            const int ms = args.at(unfreezeIdx + 1).toInt();
            QTimer::singleShot(ms, &w, [ctrl]() {
                qDebug() << "[AutoTest] 恢复 50Hz 指令流";
                ctrl->SetPaused(false);
            });
        }

        const int remRecStartIdx = args.indexOf("--remote-record-after");
        if (w.Player() && remRecStartIdx >= 0 && remRecStartIdx + 1 < args.size())
        {
            const int ms = args.at(remRecStartIdx + 1).toInt();
            QTimer::singleShot(ms, &w, [&w]() {
                qDebug() << "[AutoTest] 下发信令 RECORD_CTRL START";
                w.Player()->StartRemoteRecording(QStringLiteral("autotest"));
            });
        }
        const int remRecStopIdx = args.indexOf("--remote-record-stop-after");
        if (w.Player() && remRecStopIdx >= 0 && remRecStopIdx + 1 < args.size())
        {
            const int ms = args.at(remRecStopIdx + 1).toInt();
            QTimer::singleShot(ms, &w, [&w]() {
                qDebug() << "[AutoTest] 下发信令 RECORD_CTRL STOP";
                w.Player()->StopRemoteRecording();
            });
        }

        if (ctrl && args.contains("--gamepad-test"))
        {
            // 虚拟手柄全流程测试：死区归零 -> 摇杆速度/云台映射 -> 云台锁 -> B 键急停 -> Start 解除
            QTimer::singleShot(800, &w, [ctrl]() {
                GamepadInput::State st;
                // 低于 0.15 死区应归零
                st.left_y = GamepadInput::NormalizeAxis(3000, 0.15f);
                st.left_x = GamepadInput::NormalizeAxis(-2500, 0.15f);
                qDebug() << "[GamepadTest] 阶段1(死区验证): left_y=" << st.left_y << "left_x=" << st.left_x;
                ctrl->InjectGamepadState(st);
            });
            QTimer::singleShot(1600, &w, [ctrl]() {
                GamepadInput::State st;
                st.left_y = GamepadInput::NormalizeAxis(26000, 0.15f);
                st.left_x = GamepadInput::NormalizeAxis(-18000, 0.15f);
                st.right_x = GamepadInput::NormalizeAxis(-20000, 0.15f);
                st.right_y = GamepadInput::NormalizeAxis(16000, 0.15f);
                qDebug() << "[GamepadTest] 阶段2(摇杆驱动): ly=" << st.left_y << "lx=" << st.left_x
                         << "rx=" << st.right_x << "ry=" << st.right_y;
                ctrl->InjectGamepadState(st);
            });
            QTimer::singleShot(3000, &w, [ctrl]() {
                GamepadInput::State st;
                st.left_y = 0.5f;
                st.right_x = 0.8f;
                st.btn_gimbal_lock = true; // LB 切换云台锁
                qDebug() << "[GamepadTest] 阶段3(LB 云台锁定)";
                ctrl->InjectGamepadState(st);
            });
            QTimer::singleShot(4200, &w, [ctrl]() {
                GamepadInput::State st;
                st.btn_estop = true; // B 键急停
                qDebug() << "[GamepadTest] 阶段4(B 键急停)";
                ctrl->InjectGamepadState(st);
            });
            QTimer::singleShot(5200, &w, [ctrl]() {
                GamepadInput::State st;
                st.btn_release = true; // Start 键解除急停
                qDebug() << "[GamepadTest] 阶段5(Start 解除急停)";
                ctrl->InjectGamepadState(st);
            });
            QTimer::singleShot(5800, &w, [ctrl]() {
                ctrl->ClearInjectedGamepad();
            });
        }

        return a.exec();
    }

    // 调试入口 3：ECloudAssistant.exe --multiview <spec1> <spec2> [...]
    // 支持最多 4 路并发视频渲染（sig://ip:port/code、rtmp://... 或本地文件）
    const int mvIdx = args.indexOf("--multiview");
    if (mvIdx >= 0 && mvIdx + 1 < args.size())
    {
        QStringList sources;
        for (int i = mvIdx + 1; i < args.size() && sources.size() < 4; ++i)
        {
            if (args.at(i).startsWith("--"))
            {
                break;
            }
            sources.append(args.at(i));
        }

        EventLoop loop(4);
        MultiViewWgt mv(&loop, nullptr);
        mv.show();
        mv.OpenSources(sources);

        const int driveTileIdx = args.indexOf("--drive-tile");
        if (driveTileIdx >= 0 && driveTileIdx + 5 < args.size())
        {
            const int tidx = args.at(driveTileIdx + 1).toInt();
            const float lin = args.at(driveTileIdx + 2).toFloat();
            const float ang = args.at(driveTileIdx + 3).toFloat();
            const float pan = args.at(driveTileIdx + 4).toFloat();
            const float tilt = args.at(driveTileIdx + 5).toFloat();
            QTimer::singleShot(1500, &mv, [&mv, tidx, lin, ang, pan, tilt]() {
                AVPlayer* p = mv.PlayerAt(tidx);
                if (p && p->GetTeleopController())
                {
                    qDebug() << "[MultiViewTest] 注入运动指令 Tile" << tidx << lin << ang << pan << tilt;
                    p->GetTeleopController()->SetOverride(lin, ang, pan, tilt);
                }
            });
        }

        const int swIdx = args.indexOf("--switch-tile-after");
        if (swIdx >= 0 && swIdx + 2 < args.size())
        {
            const int delayMs = args.at(swIdx + 1).toInt();
            const int tidx = args.at(swIdx + 2).toInt();
            QTimer::singleShot(delayMs, &mv, [&mv, tidx]() {
                mv.SetActiveTile(tidx);
            });
        }

        const int maxIdx = args.indexOf("--maximize-after");
        if (maxIdx >= 0 && maxIdx + 2 < args.size())
        {
            const int delayMs = args.at(maxIdx + 1).toInt();
            const int tidx = args.at(maxIdx + 2).toInt();
            QTimer::singleShot(delayMs, &mv, [&mv, tidx]() {
                mv.ToggleMaximizeTile(tidx);
            });
        }

        return a.exec();
    }

    // 调试入口 4：ECloudAssistant.exe --push <rtmpUrl> [--source robot|gdi] [--quit-after <ms>]
    // 验证客户端自研 RtmpPushManager 推流到 RtmpServer。
    const int pushIdx = args.indexOf("--push");
    if (pushIdx >= 0 && pushIdx + 1 < args.size())
    {
        const QString url = args.at(pushIdx + 1);
        QString srcMode = "robot";
        const int srcIdx = args.indexOf("--source");
        if (srcIdx >= 0 && srcIdx + 1 < args.size())
        {
            srcMode = args.at(srcIdx + 1);
        }

        RtmpPushManager pusher;
        RobotFrameSource* rawRobotSrc = nullptr;
        std::atomic<bool> feedStop{false};
        std::unique_ptr<std::thread> feedThread;

        if (srcMode == "robot")
        {
            auto src = std::unique_ptr<RobotFrameSource>(new RobotFrameSource(640, 360, 3));
            rawRobotSrc = src.get();
            pusher.SetVideoSource(std::move(src));
        }

        if (!pusher.Open(url))
        {
            qWarning() << "[PushTest] 打开推流地址失败:" << url;
            return 3;
        }
        qDebug() << "[PushTest] 推流已启动:" << url << "source=" << srcMode;

        if (rawRobotSrc)
        {
            feedThread.reset(new std::thread([rawRobotSrc, &feedStop]() {
                const quint32 w = 640, h = 360;
                std::vector<quint8> bgra(w * h * 4, 0);
                uint32_t idx = 0;
                while (!feedStop.load())
                {
                    for (quint32 y = 0; y < h; ++y)
                    {
                        quint8* row = bgra.data() + y * w * 4;
                        for (quint32 x = 0; x < w; ++x)
                        {
                            quint8 band = static_cast<quint8>(((x + idx * 6) / 40) & 1 ? 220 : 40);
                            row[x * 4 + 0] = static_cast<quint8>((y * 255) / h);
                            row[x * 4 + 1] = band;
                            row[x * 4 + 2] = static_cast<quint8>((x * 255) / w);
                            row[x * 4 + 3] = 255;
                        }
                    }
                    rawRobotSrc->PushFrame(bgra.data(), static_cast<quint32>(bgra.size()), w, h);
                    ++idx;
                    std::this_thread::sleep_for(std::chrono::milliseconds(33));
                }
            }));
        }

        const int ret = a.exec();
        feedStop.store(true);
        if (feedThread && feedThread->joinable())
        {
            feedThread->join();
        }
        return ret;
    }

    ECloudAssistant w;
    w.show();

    if (args.contains("--auto-login") && w.GetMainWgt() && w.GetMainWgt()->GetLoginWgt())
    {
        LoginWgt* loginWgt = w.GetMainWgt()->GetLoginWgt();
        RemoteWgt* remoteWgt = w.GetMainWgt()->GetRemoteWgt();

        const int autoRemoteIdx = args.indexOf("--auto-remote");
        if (autoRemoteIdx >= 0 && autoRemoteIdx + 1 < args.size() && remoteWgt)
        {
            const QString targetCodes = args.at(autoRemoteIdx + 1);
            QObject::connect(loginWgt, &LoginWgt::sig_logined, remoteWgt, [remoteWgt, targetCodes]() {
                QTimer::singleShot(400, remoteWgt, [remoteWgt, targetCodes]() {
                    qDebug() << "[AutoLogin] 自动发起远程连接:" << targetCodes;
                    remoteWgt->SetRemoteCode(targetCodes);
                    remoteWgt->TriggerStartRemote();
                });
            });
        }

        QTimer::singleShot(400, loginWgt, &LoginWgt::TriggerLogin);
    }

    return a.exec();
}
