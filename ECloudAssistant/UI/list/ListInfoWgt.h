#ifndef LISTINFOWGT_H
#define LISTINFOWGT_H
#include <QWidget>
#include <QPushButton>
#include <vector>
class CustomWgt;
class ListWidget;
class ListInfoWgt : public QWidget
{
    Q_OBJECT
public:
    explicit ListInfoWgt(QWidget *parent = nullptr);
    void SetSelectedPage(int pageIndex);
signals:
    void sig_Select(int index);
    void sig_quitRequested();
protected slots:
    void HandleItemSelect(int index);
private:
    QPushButton* userBtn_;
    ListWidget* listWgt_;
    QPushButton* quitBtn_;
    std::vector<CustomWgt*> customWgts_;
};

#endif // LISTINFOWGT_H
