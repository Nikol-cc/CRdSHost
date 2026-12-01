#include "FramePlotWidget.h"

#include <QContextMenuEvent>
#include <QFileDialog>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace {
constexpr double kLogFloor = 1e-12;
}

FramePlotWidget::FramePlotWidget(const QString &title, QWidget *parent) : QWidget(parent), m_title(title)
{
    setMouseTracking(true);
    setAutoFillBackground(true);
    QPalette pal = palette();
    pal.setColor(QPalette::Window, Qt::white);
    setPalette(pal);
}

int FramePlotWidget::addSeries(const QString &name, const QColor &color, Qt::PenStyle style, bool dots)
{
    Series s;
    s.name = name;
    s.color = color;
    s.style = style;
    s.dots = dots;
    m_series.push_back(s);
    return m_series.size() - 1;
}

void FramePlotWidget::setSeriesVisible(int idx, bool visible)
{
    if (idx < 0 || idx >= m_series.size())
        return;
    m_series[idx].visible = visible;
    updateRange();
    update();
}

void FramePlotWidget::setData(int idx, const QVector<double> &x, const QVector<double> &y)
{
    if (idx < 0 || idx >= m_series.size())
        return;
    const int n = std::min(x.size(), y.size());
    m_series[idx].x = x.mid(0, n);
    m_series[idx].y = y.mid(0, n);
    updateRange();
    update();
}

void FramePlotWidget::setWaveform(int idx, const float *data, int n, double x0, double dx, double yScale)
{
    if (idx < 0 || idx >= m_series.size())
        return;
    Series &s = m_series[idx];
    if (!data || n <= 0) {
        s.x.clear();
        s.y.clear();
    } else {
        s.x.resize(n);
        s.y.resize(n);
        for (int i = 0; i < n; ++i) {
            s.x[i] = x0 + i * dx;
            s.y[i] = static_cast<double>(data[i]) * yScale;
        }
    }
    updateRange();
    update();
}

void FramePlotWidget::appendPoint(int idx, double x, double y, int maxPoints)
{
    if (idx < 0 || idx >= m_series.size())
        return;
    Series &s = m_series[idx];
    s.x.push_back(x);
    s.y.push_back(y);
    if (maxPoints > 0 && s.x.size() > maxPoints + maxPoints / 10) {
        // 一次丢一批，避免每点都搬移内存
        const int drop = s.x.size() - maxPoints;
        s.x.remove(0, drop);
        s.y.remove(0, drop);
    }
    updateRange();
    update();
}

void FramePlotWidget::clearData()
{
    for (Series &s : m_series) {
        s.x.clear();
        s.y.clear();
    }
    updateRange();
    update();
}

void FramePlotWidget::setAxisLabels(const QString &xLabel, const QString &yLabel)
{
    m_xLabel = xLabel;
    m_yLabel = yLabel;
    update();
}

void FramePlotWidget::setLogY(bool on)
{
    if (m_logY == on)
        return;
    m_logY = on;
    const bool wasLocked = m_locked;
    m_locked = false;  // 坐标系变了，锁定区间无意义
    updateRange();
    if (wasLocked)
        emit lockedChanged(false);
    update();
}

void FramePlotWidget::setLocked(bool on)
{
    if (m_locked == on)
        return;
    m_locked = on;
    if (!on)
        updateRange();
    emit lockedChanged(on);
    update();
}

void FramePlotWidget::autoScale()
{
    setLocked(false);
    updateRange();
    update();
}

double FramePlotWidget::mapY(double v) const
{
    return m_logY ? std::log10(std::max(v, kLogFloor)) : v;
}

double FramePlotWidget::unmapY(double a) const
{
    return m_logY ? std::pow(10.0, a) : a;
}

void FramePlotWidget::updateRange()
{
    if (m_locked)
        return;
    double x0 = std::numeric_limits<double>::max(), x1 = -x0;
    double y0 = x0, y1 = -x0;
    for (const Series &s : std::as_const(m_series)) {
        if (!s.visible || s.x.isEmpty())
            continue;
        x0 = std::min(x0, s.x.front());
        x1 = std::max(x1, s.x.back());
        for (double v : s.y) {
            if (!std::isfinite(v) || (m_logY && v <= 0.0))
                continue;
            const double a = mapY(v);
            y0 = std::min(y0, a);
            y1 = std::max(y1, a);
        }
    }
    if (x0 > x1) {
        x0 = 0;
        x1 = 1;
    }
    if (y0 > y1) {
        y0 = 0;
        y1 = 1;
    }
    if (x1 - x0 < 1e-300)
        x1 = x0 + 1.0;
    double span = y1 - y0;
    if (span < 1e-300)
        span = std::max(std::fabs(y0) * 0.1, 1e-9);
    m_x0 = x0;
    m_x1 = x1;
    m_y0 = y0 - span * 0.05;
    m_y1 = y1 + span * 0.05;
}

QRectF FramePlotWidget::plotRect() const
{
    return QRectF(64, 24, std::max(10, width() - 64 - 14), std::max(10, height() - 24 - 36));
}

QPointF FramePlotWidget::toPixel(double x, double yAxis, const QRectF &r) const
{
    const double px = r.left() + (x - m_x0) / (m_x1 - m_x0) * r.width();
    const double py = r.bottom() - (yAxis - m_y0) / (m_y1 - m_y0) * r.height();
    return QPointF(px, py);
}

QVector<double> FramePlotWidget::niceTicks(double lo, double hi, int maxTicks)
{
    QVector<double> t;
    if (!(hi > lo) || maxTicks < 2)
        return t;
    const double raw = (hi - lo) / maxTicks;
    const double mag = std::pow(10.0, std::floor(std::log10(raw)));
    double step = mag;
    for (double m : {1.0, 2.0, 2.5, 5.0, 10.0}) {
        step = m * mag;
        if (step >= raw)
            break;
    }
    for (double v = std::ceil(lo / step) * step; v <= hi + step * 1e-9; v += step)
        t.push_back(std::fabs(v) < step * 1e-9 ? 0.0 : v);
    return t;
}

QString FramePlotWidget::fmt(double v)
{
    const double a = std::fabs(v);
    if (a != 0.0 && (a < 1e-3 || a >= 1e5))
        return QString::number(v, 'e', 2);
    return QString::number(v, 'g', 5);
}

void FramePlotWidget::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, false);
    const QRectF r = plotRect();

    // 标题
    QFont f = font();
    f.setBold(true);
    p.setFont(f);
    p.setPen(QColor(40, 40, 40));
    QString title = m_title;
    if (m_locked)
        title += QString::fromUtf8("  [锁定]");
    if (m_logY)
        title += QString::fromUtf8("  [对数]");
    p.drawText(QRectF(0, 2, width(), 20), Qt::AlignHCenter | Qt::AlignVCenter, title);
    p.setFont(font());

    // 网格与刻度
    const QFontMetrics fm(font());
    p.setPen(QColor(225, 225, 225));
    const QVector<double> xt = niceTicks(m_x0, m_x1, std::max(2, static_cast<int>(r.width() / 80)));
    for (double v : xt) {
        const double px = toPixel(v, m_y0, r).x();
        p.setPen(QColor(230, 230, 230));
        p.drawLine(QPointF(px, r.top()), QPointF(px, r.bottom()));
        p.setPen(QColor(90, 90, 90));
        const QString s = fmt(v);
        p.drawText(QPointF(px - fm.horizontalAdvance(s) / 2.0, r.bottom() + fm.ascent() + 3), s);
    }
    QVector<double> yt;
    if (m_logY) {
        for (double e = std::ceil(m_y0); e <= std::floor(m_y1); e += 1.0)
            yt.push_back(e);
        if (yt.size() < 2)
            yt = niceTicks(m_y0, m_y1, 4);
    } else {
        yt = niceTicks(m_y0, m_y1, std::max(2, static_cast<int>(r.height() / 40)));
    }
    for (double a : yt) {
        const double py = toPixel(m_x0, a, r).y();
        p.setPen(QColor(230, 230, 230));
        p.drawLine(QPointF(r.left(), py), QPointF(r.right(), py));
        p.setPen(QColor(90, 90, 90));
        const QString s = fmt(unmapY(a));
        p.drawText(QPointF(r.left() - fm.horizontalAdvance(s) - 4, py + fm.ascent() / 2.0 - 1), s);
    }
    p.setPen(QColor(120, 120, 120));
    p.drawRect(r);

    // 轴标题
    p.setPen(QColor(60, 60, 60));
    p.drawText(QRectF(r.left(), height() - fm.height() - 1, r.width(), fm.height()), Qt::AlignHCenter, m_xLabel);
    p.save();
    p.translate(12, r.center().y());
    p.rotate(-90);
    p.drawText(QRectF(-r.height() / 2, -fm.height() / 2.0 - 2, r.height(), fm.height()), Qt::AlignHCenter, m_yLabel);
    p.restore();

    // 曲线
    p.setClipRect(r.adjusted(1, 1, -1, -1));
    p.setRenderHint(QPainter::Antialiasing, true);
    const int cols = std::max(1, static_cast<int>(r.width()));
    for (const Series &s : std::as_const(m_series)) {
        if (!s.visible || s.x.isEmpty())
            continue;
        QPen pen(s.color, 1.3, s.style);
        p.setPen(pen);
        const int n = s.x.size();
        // 可见范围
        const int i0 = std::max(0, static_cast<int>(std::lower_bound(s.x.begin(), s.x.end(), m_x0) - s.x.begin()) - 1);
        const int i1 = std::min(n, static_cast<int>(std::upper_bound(s.x.begin(), s.x.end(), m_x1) - s.x.begin()) + 1);
        if (i1 - i0 <= 0)
            continue;
        if (s.dots) {
            p.setBrush(s.color);
            for (int i = i0; i < i1; ++i) {
                if (m_logY && s.y[i] <= 0.0)
                    continue;
                p.drawEllipse(toPixel(s.x[i], mapY(s.y[i]), r), 2.2, 2.2);
            }
            p.setBrush(Qt::NoBrush);
            continue;
        }
        QPainterPath path;
        bool started = false;
        auto addPt = [&](const QPointF &pt) {
            if (!started) {
                path.moveTo(pt);
                started = true;
            } else {
                path.lineTo(pt);
            }
        };
        if (i1 - i0 > 2 * cols) {
            // 按像素列做 min/max 抽稀
            int col = -1;
            double mn = 0, mx = 0;
            for (int i = i0; i < i1; ++i) {
                if (m_logY && s.y[i] <= 0.0)
                    continue;
                const int c = static_cast<int>((s.x[i] - m_x0) / (m_x1 - m_x0) * cols);
                const double a = mapY(s.y[i]);
                if (c != col) {
                    if (col >= 0) {
                        const double px = r.left() + (col + 0.5);
                        addPt(QPointF(px, toPixel(0, mn, r).y()));
                        addPt(QPointF(px, toPixel(0, mx, r).y()));
                    }
                    col = c;
                    mn = mx = a;
                } else {
                    mn = std::min(mn, a);
                    mx = std::max(mx, a);
                }
            }
            if (col >= 0) {
                const double px = r.left() + (col + 0.5);
                addPt(QPointF(px, toPixel(0, mn, r).y()));
                addPt(QPointF(px, toPixel(0, mx, r).y()));
            }
        } else {
            for (int i = i0; i < i1; ++i) {
                if (m_logY && s.y[i] <= 0.0) {
                    started = false;  // 对数轴上断开非正值
                    continue;
                }
                const QPointF pt = toPixel(s.x[i], mapY(s.y[i]), r);
                if (!started) {
                    path.moveTo(pt);
                    started = true;
                } else {
                    path.lineTo(pt);
                }
            }
        }
        p.drawPath(path);
    }
    p.setClipping(false);
    p.setRenderHint(QPainter::Antialiasing, false);

    // 图例
    int ly = static_cast<int>(r.top()) + 4;
    for (const Series &s : std::as_const(m_series)) {
        if (!s.visible || s.name.isEmpty() || s.x.isEmpty())
            continue;
        const int w = fm.horizontalAdvance(s.name);
        const int lx = static_cast<int>(r.right()) - w - 28;
        p.fillRect(QRect(lx - 4, ly - 1, w + 30, fm.height() + 2), QColor(255, 255, 255, 210));
        p.setPen(QPen(s.color, 2, s.style));
        p.drawLine(lx, ly + fm.height() / 2, lx + 18, ly + fm.height() / 2);
        p.setPen(QColor(50, 50, 50));
        p.drawText(lx + 22, ly + fm.ascent(), s.name);
        ly += fm.height() + 2;
    }

    // 十字线与读数
    if (m_hover && r.contains(m_mouse)) {
        p.setPen(QPen(QColor(150, 150, 150), 1, Qt::DashLine));
        p.drawLine(QPointF(m_mouse.x(), r.top()), QPointF(m_mouse.x(), r.bottom()));
        p.drawLine(QPointF(r.left(), m_mouse.y()), QPointF(r.right(), m_mouse.y()));
        const double x = m_x0 + (m_mouse.x() - r.left()) / r.width() * (m_x1 - m_x0);
        QStringList lines;
        lines << QStringLiteral("x = %1").arg(fmt(x));
        for (const Series &s : std::as_const(m_series)) {
            if (!s.visible || s.x.isEmpty())
                continue;
            int i = static_cast<int>(std::lower_bound(s.x.begin(), s.x.end(), x) - s.x.begin());
            if (i >= s.x.size())
                i = s.x.size() - 1;
            if (i > 0 && std::fabs(s.x[i - 1] - x) < std::fabs(s.x[i] - x))
                --i;
            lines << QStringLiteral("%1 = %2").arg(s.name.isEmpty() ? QStringLiteral("y") : s.name, fmt(s.y[i]));
        }
        int bw = 0;
        for (const QString &l : std::as_const(lines))
            bw = std::max(bw, fm.horizontalAdvance(l));
        const int bh = lines.size() * fm.height() + 6;
        QPointF tl = m_mouse + QPointF(12, 12);
        if (tl.x() + bw + 10 > r.right())
            tl.setX(m_mouse.x() - bw - 22);
        if (tl.y() + bh > r.bottom())
            tl.setY(m_mouse.y() - bh - 12);
        p.fillRect(QRectF(tl, QSizeF(bw + 10, bh)), QColor(255, 255, 240, 235));
        p.setPen(QColor(80, 80, 80));
        p.drawRect(QRectF(tl, QSizeF(bw + 10, bh)));
        for (int k = 0; k < lines.size(); ++k)
            p.drawText(QPointF(tl.x() + 5, tl.y() + 3 + fm.ascent() + k * fm.height()), lines[k]);
    }
}

void FramePlotWidget::mouseMoveEvent(QMouseEvent *e)
{
    m_hover = true;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    m_mouse = e->position();
#else
    m_mouse = e->localPos();
#endif
    update();
}

void FramePlotWidget::leaveEvent(QEvent *)
{
    m_hover = false;
    update();
}

void FramePlotWidget::mouseDoubleClickEvent(QMouseEvent *)
{
    autoScale();
}

void FramePlotWidget::contextMenuEvent(QContextMenuEvent *e)
{
    QMenu menu(this);
    QAction *aAuto = menu.addAction(QString::fromUtf8("自动缩放（双击）"));
    QAction *aLock = menu.addAction(QString::fromUtf8("锁定当前区间"));
    aLock->setCheckable(true);
    aLock->setChecked(m_locked);
    QAction *aLog = menu.addAction(QString::fromUtf8("对数 Y 轴"));
    aLog->setCheckable(true);
    aLog->setChecked(m_logY);
    menu.addSeparator();
    QAction *aPng = menu.addAction(QString::fromUtf8("导出 PNG…"));
    QAction *chosen = menu.exec(e->globalPos());
    if (chosen == aAuto) {
        autoScale();
    } else if (chosen == aLock) {
        setLocked(aLock->isChecked());
    } else if (chosen == aLog) {
        setLogY(aLog->isChecked());
    } else if (chosen == aPng) {
        const QString path = QFileDialog::getSaveFileName(this, QString::fromUtf8("导出 PNG"), m_title + QStringLiteral(".png"),
                                                          QStringLiteral("PNG (*.png)"));
        if (!path.isEmpty())
            exportPng(path);
    }
}

bool FramePlotWidget::exportPng(const QString &path)
{
    const bool hover = m_hover;
    m_hover = false;  // 导出时不带十字线
    const QPixmap pm = grab();
    m_hover = hover;
    return pm.save(path, "PNG");
}
