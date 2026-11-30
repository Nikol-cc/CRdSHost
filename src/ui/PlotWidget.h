#pragma once

#include <QStringList>
#include <QVector>
#include <QWidget>

class DataStore;

// 轻量实时曲线控件（纯 QPainter，不依赖 Qt Charts / QCustomPlot）
// - 滚轮：缩放时间窗口；暂停时以光标为中心缩放
// - 左键拖动：自动暂停并平移
// - 双击：恢复实时跟随
// - 鼠标悬停：十字线 + 各通道数值
// 点数超过像素宽度时按像素列做 min/max 抽稀，长时间窗口也不会卡。
class PlotWidget : public QWidget {
    Q_OBJECT
public:
    explicit PlotWidget(QWidget *parent = nullptr);

    void setStore(const DataStore *store);
    void setChannelVisible(int ch, bool visible);
    bool channelVisible(int ch) const;
    void setChannelNames(const QStringList &names);

    void setWindowSeconds(double s);
    double windowSeconds() const { return m_window; }
    void setPaused(bool paused);
    bool isPaused() const { return m_paused; }
    void setAutoY(bool on);
    void setYRange(double lo, double hi);

    static QColor channelColor(int ch);

signals:
    void windowSecondsChanged(double seconds);
    void pausedChanged(bool paused);

protected:
    void paintEvent(QPaintEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    QRectF plotRect() const;
    double currentRight() const;
    QString channelName(int ch) const;

    const DataStore *m_store = nullptr;
    QVector<bool> m_hidden;
    QStringList m_names;

    double m_window = 10.0;
    bool m_paused = false;
    double m_pausedRight = 0;
    bool m_autoY = true;
    double m_yLo = -1, m_yHi = 1;

    bool m_dragging = false;
    QPoint m_dragStart;
    double m_dragRight0 = 0;
    QPoint m_hover;
    bool m_hasHover = false;
};
