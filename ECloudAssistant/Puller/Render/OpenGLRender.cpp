#include "OpenGLRender.h"
//添加着色器
#include <QMovie>
#include <QShowEvent>
#include <QResizeEvent>
#include <QDebug>
#include <QFile>
#include "../../../common/teleop_protocol.h"

static GLfloat vertices[] = {
    1.0f,1.0f,0.0f,1.0f,1.0f,
    1.0f,-1.0f,0.0f,1.0f,0.0f,
    -1.0f,-1.0f,0.0f,0.0f,0.0f,
    -1.0f,1.0f,0.0f,0.0f,1.0f
};

//索引
static GLuint indices[] =
    {
    0,1,3,
    1,2,3
};

OpenGLRender::OpenGLRender(QWidget *parent, Qt::WindowFlags f)
    :QOpenGLWidget(parent,f)
{
    m_pos = QPoint(0,0);
    m_zoomSize = QSize(0,0);
    m_rect.setRect(0,0,0,0);
    this->setMouseTracking(true);

    const QSize initial = parent ? parent->size() : QSize(640,360);

    label_ = new QLabel(this);
    label_->resize(initial);
    this->resize(initial);
    this->setMinimumSize(400,250);
}

OpenGLRender::~OpenGLRender()
{
    // 上下文有效时先在上下文里释放纹理，再删对象；
    // 无效时（从未显示过）也要把 C++ 对象删掉，否则是内存泄漏。
    if(isValid())
    {
        this->makeCurrent();
        freeTexYUV420P();
        glDeleteBuffers(1,&VBO);
        glDeleteBuffers(1,&EBO);
        glDeleteVertexArrays(1,&VAO);
        this->doneCurrent();
    }
    else
    {
        delete texY_;
        delete texU_;
        delete texV_;
        texY_ = nullptr;
        texU_ = nullptr;
        texV_ = nullptr;
    }
    delete program_;
    program_ = nullptr;
}

void OpenGLRender::clearVideo()
{
    pendingDraw_=false;
    if(isValid()) {
        makeCurrent();
        freeTexYUV420P();
        doneCurrent();
        update();
    }
}

void OpenGLRender::Repaint(AVFramePtr frame)
{
    //重绘视频数据
    if(!frame || frame->width == 0 || frame->height == 0)
    {
        return;
    }
    //开始绘制的时候去结束
    if(label_)
    {
        label_->hide();
        delete label_;
        label_ = nullptr;
    }

    // 纹理上传是 GL 调用，必须在当前上下文里做。
    // 这个槽虽然是 GUI 线程执行的，但此时并没有绑定 context，
    // 不 makeCurrent 的话 setData 会写到不存在的上下文上，画面永远是黑的。
    this->makeCurrent();
    repaintTexYUV420P(frame);
    pendingDraw_=true;
    this->doneCurrent();

    //调用这个paintGL()来去绘制
    this->update();
}

void OpenGLRender::GetPosRation(MouseMove_body& body)
{
    if(m_rect.width() <= 0 || m_rect.height() <= 0)
    {
        body.xl_ratio = body.xr_ratio = body.yl_ratio = body.yr_ratio = 0;
        return;
    }

    //需要获取当前鼠标位置
    QPoint localMousePos = this->mapFromGlobal(QCursor::pos()) - m_rect.topLeft();
    //获取x,y相对于这个宽高的比值
    double x = (static_cast<double>(localMousePos.x()) / static_cast<double>(m_rect.width())) * 100;
    double y = (static_cast<double>(localMousePos.y()) / static_cast<double>(m_rect.height())) * 100;

    //设置这个结构体的x,y
    body.xl_ratio = static_cast<uint8_t>(x);
    body.xr_ratio = static_cast<uint8_t>((x - static_cast<double>(body.xl_ratio)) * 100);
    body.yl_ratio = static_cast<uint8_t>(y);
    body.yr_ratio = static_cast<uint8_t>((y - static_cast<double>(body.yl_ratio)) * 100);
}

void OpenGLRender::showEvent(QShowEvent *event)
{
    QOpenGLWidget::showEvent(event);

    // 原实现每次 show 都 new QMovie 且从不释放，反复切换页面会一直涨内存。
    // 资源不存在时直接跳过，避免占位动画把首帧挡住。
    if(label_ && label_->movie() == nullptr && QFile::exists(":/UI/brown/center/loading.gif"))
    {
        QMovie* movie = new QMovie(":/UI/brown/center/loading.gif", QByteArray(), label_);
        label_->setMovie(movie);
        movie->start();
        label_->show();
    }
}

void OpenGLRender::initializeGL()
{
    //初始化opengl
    if(!initializeOpenGLFunctions())
    {
        qWarning() << "initializeOpenGLFunctions 失败：需要 OpenGL 3.3 Core 上下文";
        return;
    }

    //加载脚本 顶点着色器，片段着色器
    program_ = new QOpenGLShaderProgram();

    if(!program_->addShaderFromSourceFile(QOpenGLShader::Vertex,":/UI/brown/vertex.vsh"))
    {
        qWarning() << "顶点着色器编译失败:" << program_->log();
    }
    if(!program_->addShaderFromSourceFile(QOpenGLShader::Fragment,":/UI/brown/fragment.fsh"))
    {
        qWarning() << "片段着色器编译失败:" << program_->log();
    }
    //链接
    if(!program_->link())
    {
        qWarning() << "着色器链接失败:" << program_->log();
        return;
    }

    //绑定YUV变量值
    program_->bind();
    program_->setUniformValue("tex_y",0);
    program_->setUniformValue("tex_u",1);
    program_->setUniformValue("tex_v",2);//后面数值就是索引，通过这个索引来去赋值

    //赋值这个坐标和纹理
    GLuint posAttr = GLuint(program_->attributeLocation("aPos"));
    GLuint texCord = GLuint(program_->attributeLocation("aTexCord"));

    //创建VAO
    glGenVertexArrays(1,&VAO);
    //绑定VAO
    glBindVertexArray(VAO);

    //创建VBO
    glGenBuffers(1,&VBO);
    glBindBuffer(GL_ARRAY_BUFFER,VBO);

    //创建EBO
    glGenBuffers(1,&EBO);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,EBO);

    //创建一个新的数据存储
    glBufferData(GL_ARRAY_BUFFER,
                 sizeof(vertices),
                 vertices,
                 GL_STATIC_DRAW); //准备数组

    //将顶点索引传入EBO缓存
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,sizeof(indices),indices,GL_STATIC_DRAW);
    //数值顶点坐标
    glVertexAttribPointer(posAttr,
                           3,
                           GL_FLOAT,
                           GL_FALSE,
                           5 * sizeof(GLfloat),
                           nullptr);
    //启用这个顶点数组
    glEnableVertexAttribArray(posAttr);

    //数组纹理坐标
    glVertexAttribPointer(texCord,2,GL_FLOAT,GL_FALSE,5 * sizeof(GLfloat),
                          reinterpret_cast<const GLvoid*>(3 * sizeof(GLfloat)));

    //启用这个纹理
    glEnableVertexAttribArray(texCord);

    glBindBuffer(GL_ARRAY_BUFFER,0);
    glBindVertexArray(0);
    //清空这个窗口颜色
    glClearColor(0.0f,0.0f,0.0f,1.0f);
}

void OpenGLRender::resizeGL(int w, int h)
{
    // 首帧到达之前 m_size 是 0，原来的除法会得到 NaN / inf，
    // 进而把 m_rect 算成一个无效矩形，画面永远不会出现。
    if(w <= 0 || h <= 0 || m_size.width() <= 0 || m_size.height() <= 0)
    {
        return;
    }

    //计算显示图片窗口大小，来实现长宽等比缩放
    if((double(w) / h) < (double(m_size.width()) / m_size.height()))
    {
        //更新大小
        m_zoomSize.setWidth(w);
        m_zoomSize.setHeight(((double(w) / m_size.width()) * m_size.height()));//来去缩放大小
    }
    else
    {
        m_zoomSize.setHeight(h);
        m_zoomSize.setWidth(((double(h) / m_size.height()) * m_size.width()));
    }
    //更新位置pos
    m_pos.setX(double(w - m_zoomSize.width()) / 2);
    m_pos.setY(double(h - m_zoomSize.height()) / 2);
    m_rect.setRect(m_pos.x(),m_pos.y(),m_zoomSize.width(),m_zoomSize.height());
    //更新这个宽高
    if(label_)
    {
        label_->resize(w,h);
    }
    this->update(QRect(0,0,w,h));
}

void OpenGLRender::paintGL()
{
    //重绘制之前清空上一次颜色
    glClear(GL_COLOR_BUFFER_BIT);

    if(!program_ || !texY_ || !texU_ || !texV_)
    {
        return;
    }

    //更新视图
    // m_pos / m_zoomSize 是按逻辑像素算的（resizeGL 拿到的也是逻辑像素），
    // 而 glViewport 的坐标系是帧缓冲的设备像素。
    // 在 125%/150%/175% 缩放的高分屏上不做换算，画面只会占左下角一小块。
    const qreal dpr = devicePixelRatioF();
    glViewport(static_cast<GLint>(m_pos.x() * dpr),
               static_cast<GLint>(m_pos.y() * dpr),
               static_cast<GLsizei>(m_zoomSize.width() * dpr),
               static_cast<GLsizei>(m_zoomSize.height() * dpr));
    //绑定着色器，开始渲染
    program_->bind();

    //绑定纹理
    texY_->bind(0);
    texU_->bind(1);
    texV_->bind(2);

    //绑定VAO
    glBindVertexArray(VAO);

    //绘制
    glDrawElements(GL_TRIANGLES,
                   6,
                   GL_UNSIGNED_INT,
                   nullptr);
    glBindVertexArray(0);
    if (pendingDraw_) {
        pendingDraw_=false;
        auto error=glGetError();
        if(error==GL_NO_ERROR) emit videoDrawn();
        else qWarning()<<"OpenGL draw error"<<error;
    }

    //释放纹理
    texY_->release();
    texU_->release();
    texV_->release();

    //释放这个着色器程序
    program_->release();
}

void OpenGLRender::repaintTexYUV420P(AVFramePtr frame)
{
    //更新yuv420p纹理
    if(frame->width != m_size.width() || frame->height != m_size.height())
    {
        //释放yuv420p,重新初始化这个yuv
        freeTexYUV420P();
    }
    //重新初始化
    initTexYUV420P(frame);

    //传值
    // 每个平面的高度不同：Y 是 H，U/V 是 H/2。
    // 原实现只给 Y 设了 imageHeight 且之后没改，U/V 会按整帧高度去取值，
    // 越过自己的缓冲区末尾。
    options_.setImageHeight(frame->height);
    options_.setRowLength(frame->linesize[0]);
    //设置图片数据
    texY_->setData(QOpenGLTexture::Red,QOpenGLTexture::UInt8,static_cast<const void*>(frame->data[0]),&options_);

    options_.setImageHeight(frame->height / 2);
    options_.setRowLength(frame->linesize[1]);
    texU_->setData(QOpenGLTexture::Red,QOpenGLTexture::UInt8,static_cast<const void*>(frame->data[1]),&options_);
    options_.setRowLength(frame->linesize[2]);
    texV_->setData(QOpenGLTexture::Red,QOpenGLTexture::UInt8,static_cast<const void*>(frame->data[2]),&options_);
}

void OpenGLRender::initTexYUV420P(AVFramePtr frame)
{
    //初始化420p
    //初始化yuv纹理
    if(!texY_)
    {
        texY_ = new QOpenGLTexture(QOpenGLTexture::Target2D);
        //设置大小
        texY_->setSize(frame->width,frame->height);
        //纹理属性
        // 只用 Linear：视频每帧都会整体重传，不会去生成 mipmap。
        // 如果过滤方式带 MipMap，纹理的完整层被判定为 incomplete，
        // 缩放时采样到的就是未初始化的层，表现为花屏或黑屏。
        texY_->setMinMagFilters(QOpenGLTexture::Linear,QOpenGLTexture::Linear);
        texY_->setFormat(QOpenGLTexture::R8_UNorm);
        texY_->allocateStorage();
        //更新宽高
        m_size.setWidth(frame->width);
        m_size.setHeight(frame->height);
        //重置宽高
        this->resizeGL(this->width(),this->height());
    }
    if(!texU_)
    {
        texU_ = new QOpenGLTexture(QOpenGLTexture::Target2D);
        //设置大小
        texU_->setSize(frame->width / 2,frame->height / 2);
        //纹理属性
        texU_->setMinMagFilters(QOpenGLTexture::Linear,QOpenGLTexture::Linear);
        texU_->setFormat(QOpenGLTexture::R8_UNorm);
        texU_->allocateStorage();
    }
    if(!texV_)
    {
        texV_ = new QOpenGLTexture(QOpenGLTexture::Target2D);
        //设置大小
        texV_->setSize(frame->width / 2,frame->height / 2);
        //纹理属性
        texV_->setMinMagFilters(QOpenGLTexture::Linear,QOpenGLTexture::Linear);
        texV_->setFormat(QOpenGLTexture::R8_UNorm);
        texV_->allocateStorage();
    }
}

void OpenGLRender::freeTexYUV420P()
{
    //释放资源
    if(texY_)
    {
        texY_->destroy();
        delete texY_;
        texY_ = nullptr;
    }
    if(texU_)
    {
        texU_->destroy();
        delete texU_;
        texU_ = nullptr;
    }
    if(texV_)
    {
        texV_->destroy();
        delete texV_;
        texV_ = nullptr;
    }
}
