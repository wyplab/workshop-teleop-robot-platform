#include "ListInfoWgt.h"
#include <QVBoxLayout>
#include "ListWidget.h"
#include "CustomWgt.h"
#include "StyleLoader.h"

ListInfoWgt::ListInfoWgt(QWidget *parent)
    : QWidget{parent}
{
    setWindowFlag(Qt::FramelessWindowHint);
    setAttribute(Qt::WA_StyledBackground);
    setFixedSize(200, 540);

    userBtn_ = new QPushButton(this);
    listWgt_ = new ListWidget(this);

    userBtn_->setObjectName("user_Btn");
    listWgt_->setObjectName("listWidget");

    connect(listWgt_, &ListWidget::itemCliked, this, &ListInfoWgt::HandleItemSelect);

    connect(userBtn_, &QPushButton::clicked, this, [this]() {
        emit sig_Select(0);
        SetSelectedPage(0);
    });

    // 添加item
    CustomWgt* rmtWgt = new CustomWgt(this);
    CustomWgt* dvcWgt = new CustomWgt(this);
    CustomWgt* setWgt = new CustomWgt(this);

    // 更新他们的图片
    rmtWgt->setImageAndText("远程控制", ":/UI/brown/list/remote.png", ":/UI/brown/list/remote_press.png", false);
    dvcWgt->setImageAndText("设备列表", ":/UI/brown/list/device.png", ":/UI/brown/list/device_press.png", false);
    setWgt->setImageAndText("高级设置", ":/UI/brown/list/setting.png", ":/UI/brown/list/setting_press.png", false);

    customWgts_.push_back(rmtWgt);
    customWgts_.push_back(dvcWgt);
    customWgts_.push_back(setWgt);

    listWgt_->AddWidget(rmtWgt);
    listWgt_->AddWidget(dvcWgt);
    listWgt_->AddWidget(setWgt);

    userBtn_->setFixedSize(100, 100);
    listWgt_->setFixedSize(200, 260);

    quitBtn_ = new QPushButton(QStringLiteral("退出程序"), this);
    quitBtn_->setFixedSize(140, 34);
    quitBtn_->setStyleSheet(
        "QPushButton { background-color: #3A2024; color: #FFCDD2; border: 1px solid #8E2A2A; border-radius: 6px; font-size: 13px; }"
        "QPushButton:hover { background-color: #922B21; color: #FFFFFF; border-color: #E74C3C; }");
    connect(quitBtn_, &QPushButton::clicked, this, &ListInfoWgt::sig_quitRequested);

    // 布局
    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->addSpacing(40);
    layout->addWidget(userBtn_, 0, Qt::AlignHCenter);
    layout->addSpacing(36);
    layout->addWidget(listWgt_, 1, Qt::AlignHCenter);
    layout->addSpacing(10);
    layout->addWidget(quitBtn_, 0, Qt::AlignHCenter);
    layout->addSpacing(22);
    layout->setContentsMargins(0, 0, 0, 0);
    setLayout(layout);

    StyleLoader::getInstance()->loadStyle(":/UI/brown/main.css", this);
}

void ListInfoWgt::SetSelectedPage(int pageIndex)
{
    if (pageIndex <= 0)
    {
        for (auto item : customWgts_)
        {
            item->setHightLight(false);
        }
        listWgt_->clearSelection();
        return;
    }
    const int idx = pageIndex - 1;
    for (int i = 0; i < static_cast<int>(customWgts_.size()); ++i)
    {
        customWgts_[i]->setHightLight(i == idx);
    }
}

void ListInfoWgt::HandleItemSelect(int index)
{
    if (index < 0 || index >= static_cast<int>(customWgts_.size()))
    {
        return;
    }
    emit sig_Select(index + 1);
    SetSelectedPage(index + 1);
}
