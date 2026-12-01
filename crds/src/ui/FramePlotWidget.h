// 整帧刷新的曲线控件（波形、拟合对比、残差、吸收谱、时序）
// 纯 QPainter，不依赖 Qt Charts。点数多于 2×像素宽时按像素列做 min/max 抽稀。
#pragma once

#include <QColor>
#include <QPointF>
#include <QString>
#include <QVector>
#include <QWidget>

class FramePlotWidget : public QWidget {
    Q_OBJECT
public:
    explicit FramePlotWidget(const QString &title, QWidget *parent = nullptr);

    int addSeries(const QString &name, const QColor &color, Qt::PenStyle style = Qt::SolidLine, bool dots = false);
    void setSeriesVisible(int idx, bool visible);

    // 整体替换数据，x 须单调递增
    void setData(int idx, const QVector<double> &x, const QVector<double> &y);
    // 等间隔波形：x = x0 + i·dx，y = data[i]·yScale
    void setWaveform(int idx, const float *data, int n, double x0, double dx, double yScale = 1.0);
    // 时序追加，超过 maxPoints 时丢掉最旧的
    void appendPoint(int idx, double x, double y, int maxPoints = 20000);
    void clearData();

    void setAxisLabels(const QString &xLabel, const QString &yLabel);
    void setLogY(bool on);
    bool logY() const { return m_logY; }
    // 锁定后坐标轴不再随数据自动缩放（规格书 3.3-2）
    void setLocked(bool on);
    bool locked() const { return m_locked; }
    void autoScale();

    QString title() const { return m_title; }
    bool exportPng(const QString &path);

    QSize sizeHint() const override { return QSize(420, 260); }
    QSize minimumSizeHint() const override { return QSize(200, 140); }

signals:
    void lockedChanged(bool locked);

protected:
    void paintEvent(QPaintEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void leaveEvent(QEvent *e) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override;
    void contextMenuEvent(QContextMenuEvent *e) override;

private:
    struct Series {
        QString name;
        QColor color;
        Qt::PenStyle style = Qt::SolidLine;
        bool dots = false;
        bool visible = true;
        QVector<double> x;
        QVector<double> y;
    };

    QRectF plotRect() const;
    void updateRange();
    double mapY(double v) const;   // 数据 → 轴坐标（对数时取 log10）
    double unmapY(double a) const;
    QPointF toPixel(double x, double y, const QRectF &r) const;
    static QVector<double> niceTicks(double lo, double hi, int maxTicks);
    static QString fmt(double v);

    QString m_title;
    QString m_xLabel;
    QString m_yLabel;
    QVector<Series> m_series;
    bool m_logY = false;
    bool m_locked = false;
    double m_x0 = 0, m_x1 = 1, m_y0 = 0, m_y1 = 1;  // 轴坐标（对数时 y 为 log10 值）
    bool m_hover = false;
    QPointF m_mouse;
};
