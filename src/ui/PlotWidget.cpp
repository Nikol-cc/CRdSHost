#include "ui/PlotWidget.h"

#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <algorithm>
#include <climits>
#include <iterator>
#include <cmath>
#include <limits>
#include <utility>

#include "core/DataStore.h"

namespace {

double niceStep(double range, int maxTicks)
{
    if (range <= 0 || maxTicks < 1)
        return 1;
    const double raw = range / maxTicks;
    const double mag = std::pow(10.0, std::floor(std::log10(raw)));
    const double r = raw / mag;
    const double s = r < 1.5 ? 1 : r < 3 ? 2 : r < 7 ? 5 : 10;
    return s * mag;
}

int decimalsFor(double step)
{
    return step >= 1 ? 0 : qBound(0, int(std::ceil(-std::log10(step))), 6);
}

const QColor kBg(24, 26, 30);
const QColor kPlotBg(14, 15, 18);
const QColor kGrid(48, 52, 60);
const QColor kAxisText(160, 166, 176);

using Series = std::deque<QPointF>;

Series::const_iterator lowerX(const Series &s, double x)
{
    return std::lower_bound(s.begin(), s.end(), x, [](const QPointF &p, double v) { return p.x() < v; });
}

} // namespace

PlotWidget::PlotWidget(QWidget *parent) : QWidget(parent)
{
    setMouseTracking(true);
    setMinimumSize(400, 250);
    setAttribute(Qt::WA_OpaquePaintEvent);
}

void PlotWidget::setStore(const DataStore *store)
{
    m_store = store;
    update();
}

void PlotWidget::setChannelVisible(int ch, bool visible)
{
    if (ch < 0)
        return;
    if (ch >= m_hidden.size())
        m_hidden.resize(ch + 1);
    m_hidden[ch] = !visible;
    update();
}

bool PlotWidget::channelVisible(int ch) const
{
    return ch >= m_hidden.size() || !m_hidden[ch];
}

void PlotWidget::setChannelNames(const QStringList &names)
{
    m_names = names;
    update();
}

void PlotWidget::setWindowSeconds(double s)
{
    s = qBound(0.05, s, 3600.0);
    if (qFuzzyCompare(s, m_window))
        return;
    m_window = s;
    emit windowSecondsChanged(s);
    update();
}

void PlotWidget::setPaused(bool paused)
{
    if (paused == m_paused)
        return;
    if (paused)
        m_pausedRight = currentRight();
    m_paused = paused;
    emit pausedChanged(paused);
    update();
}

void PlotWidget::setAutoY(bool on)
{
    m_autoY = on;
    update();
}

void PlotWidget::setYRange(double lo, double hi)
{
    if (hi <= lo)
        return;
    m_yLo = lo;
    m_yHi = hi;
    update();
}

QColor PlotWidget::channelColor(int ch)
{
    static const QColor palette[] = {
        QColor(0x4E, 0xA8, 0xFF), QColor(0xFF, 0x8C, 0x42), QColor(0x5C, 0xD6, 0x7A),
        QColor(0xF2, 0x5C, 0x7A), QColor(0xB3, 0x8C, 0xFF), QColor(0xF2, 0xD0, 0x4E),
        QColor(0x3F, 0xD4, 0xD4), QColor(0xFF, 0x9E, 0xD8), QColor(0xA8, 0xC0, 0x4E),
        QColor(0xC0, 0xC0, 0xC8),
    };
    constexpr int n = int(sizeof(palette) / sizeof(palette[0]));
    return palette[((ch % n) + n) % n];
}

QRectF PlotWidget::plotRect() const
{
    return QRectF(64, 10, qMax(10, width() - 64 - 12), qMax(10, height() - 10 - 30));
}

double PlotWidget::currentRight() const
{
    if (m_paused)
        return m_pausedRight;
    const double latest = m_store ? m_store->latestX() : 0;
    return qMax(latest, m_window);   // 刚开始时从 0 开始向右长
}

QString PlotWidget::channelName(int ch) const
{
    const QString n = m_names.value(ch);
    return n.isEmpty() ? QStringLiteral("CH%1").arg(ch) : n;
}

void PlotWidget::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), kBg);
    const QRectF pr = plotRect();
    p.fillRect(pr, kPlotBg);

    QFont font = p.font();
    font.setPointSizeF(8.5);
    p.setFont(font);
    const QFontMetrics fm(font);

    const int nch = m_store ? m_store->channelCount() : 0;
    if (nch == 0) {
        p.setPen(kAxisText);
        p.drawText(pr, Qt::AlignCenter, QString::fromUtf8("等待数据 ..."));
        return;
    }

    const double right = currentRight();
    const double left = right - m_window;

    // 1. 每个可见通道在窗口内的下标区间，同时求 Y 范围
    struct Range { size_t b = 0, e = 0; };
    std::vector<Range> ranges(static_cast<size_t>(nch));
    double lo = std::numeric_limits<double>::infinity();
    double hi = -lo;
    for (int ch = 0; ch < nch; ++ch) {
        if (!channelVisible(ch))
            continue;
        const Series &s = m_store->series(ch);
        if (s.empty())
            continue;
        auto b = lowerX(s, left);
        if (b != s.begin())
            --b;                       // 多取左边一个点，曲线从边缘接进来
        auto e = lowerX(s, right);
        if (e != s.end())
            ++e;
        ranges[size_t(ch)] = {size_t(b - s.begin()), size_t(e - s.begin())};
        if (m_autoY) {
            for (auto it = b; it != e; ++it) {
                const double v = it->y();
                if (std::isfinite(v)) {
                    lo = std::min(lo, v);
                    hi = std::max(hi, v);
                }
            }
        }
    }
    if (!m_autoY) {
        lo = m_yLo;
        hi = m_yHi;
    } else if (!(lo <= hi)) {
        lo = -1;
        hi = 1;
    } else if (hi - lo < 1e-9) {
        lo -= 1;
        hi += 1;
    } else {
        const double pad = (hi - lo) * 0.05;
        lo -= pad;
        hi += pad;
    }

    auto X = [&](double t) { return pr.left() + (t - left) / m_window * pr.width(); };
    auto Y = [&](double v) { return pr.bottom() - (v - lo) / (hi - lo) * pr.height(); };

    // 2. 网格和刻度（整数下标计数，刻度值 = k × 步长，避免浮点累加误差）
    p.setPen(QPen(kGrid, 1, Qt::DotLine));
    const double xs = niceStep(m_window, qMax(2, int(pr.width() / 90)));
    const int xd = decimalsFor(xs);
    const long long xFirst = static_cast<long long>(std::ceil(left / xs));
    const long long xLast = static_cast<long long>(std::floor((right + 1e-9) / xs));
    for (long long k = xFirst; k <= xLast; ++k) {
        const double t = static_cast<double>(k) * xs;
        const double x = X(t);
        p.setPen(QPen(kGrid, 1, Qt::DotLine));
        p.drawLine(QPointF(x, pr.top()), QPointF(x, pr.bottom()));
        p.setPen(kAxisText);
        const QString label = QString::number(t, 'f', xd) + QStringLiteral("s");
        p.drawText(QRectF(x - 40, pr.bottom() + 4, 80, 18), Qt::AlignHCenter | Qt::AlignTop, label);
    }
    const double ys = niceStep(hi - lo, qMax(2, int(pr.height() / 40)));
    const int yd = decimalsFor(ys);
    const long long yFirst = static_cast<long long>(std::ceil(lo / ys));
    const long long yLast = static_cast<long long>(std::floor((hi + 1e-12) / ys));
    for (long long k = yFirst; k <= yLast; ++k) {
        const double v = static_cast<double>(k) * ys;
        const double y = Y(v);
        p.setPen(QPen(kGrid, 1, Qt::DotLine));
        p.drawLine(QPointF(pr.left(), y), QPointF(pr.right(), y));
        p.setPen(kAxisText);
        p.drawText(QRectF(0, y - 9, pr.left() - 6, 18), Qt::AlignRight | Qt::AlignVCenter,
                   QString::number(std::abs(v) < ys * 1e-6 ? 0.0 : v, 'f', yd));
    }
    p.setPen(kGrid);
    p.drawRect(pr);

    // 3. 曲线
    p.save();
    p.setClipRect(pr);
    p.setRenderHint(QPainter::Antialiasing, true);
    const int pxWidth = qMax(1, int(pr.width()));
    for (int ch = 0; ch < nch; ++ch) {
        if (!channelVisible(ch))
            continue;
        const Series &s = m_store->series(ch);
        const Range r = ranges[size_t(ch)];
        if (r.e <= r.b)
            continue;
        const size_t count = r.e - r.b;
        QPolygonF poly;
        if (count <= size_t(pxWidth) * 2) {
            poly.reserve(int(count));
            for (size_t i = r.b; i < r.e; ++i)
                poly << QPointF(X(s[i].x()), Y(s[i].y()));
        } else {
            // 按像素列 min/max 抽稀
            poly.reserve(pxWidth * 2 + 4);
            int curCol = INT_MIN;
            double mn = 0, mx = 0, colX = 0;
            for (size_t i = r.b; i < r.e; ++i) {
                const QPointF &pt = s[i];
                const int col = int(std::floor((pt.x() - left) / m_window * pr.width()));
                if (col != curCol) {
                    if (curCol != INT_MIN)
                        poly << QPointF(colX, Y(mn)) << QPointF(colX, Y(mx));
                    curCol = col;
                    mn = mx = pt.y();
                    colX = pr.left() + col + 0.5;
                } else {
                    mn = std::min(mn, pt.y());
                    mx = std::max(mx, pt.y());
                }
            }
            if (curCol != INT_MIN)
                poly << QPointF(colX, Y(mn)) << QPointF(colX, Y(mx));
        }
        p.setPen(QPen(channelColor(ch), 1.4));
        p.drawPolyline(poly);
    }
    p.restore();

    // 4. 图例（名称 + 最新值）
    {
        QStringList lines;
        QVector<int> chs;
        for (int ch = 0; ch < nch; ++ch) {
            if (!channelVisible(ch))
                continue;
            chs << ch;
            lines << QStringLiteral("%1  %2").arg(channelName(ch)).arg(m_store->lastValue(ch), 0, 'g', 6);
        }
        int w = 0;
        for (const QString &l : std::as_const(lines))
            w = qMax(w, fm.horizontalAdvance(l));
        const int lh = fm.height() + 2;
        QRectF box(pr.left() + 8, pr.top() + 8, w + 30, lh * lines.size() + 8);
        if (!lines.isEmpty()) {
            p.fillRect(box, QColor(0, 0, 0, 150));
            for (int i = 0; i < lines.size(); ++i) {
                const double y = box.top() + 4 + i * lh + lh / 2.0;
                p.setPen(QPen(channelColor(chs[i]), 2.5));
                p.drawLine(QPointF(box.left() + 6, y), QPointF(box.left() + 20, y));
                p.setPen(Qt::white);
                p.drawText(QRectF(box.left() + 26, y - lh / 2.0, w + 4, lh), Qt::AlignVCenter, lines[i]);
            }
        }
    }

    // 5. 暂停提示
    if (m_paused) {
        const QString tip = QString::fromUtf8("已暂停 · 拖动平移 · 双击恢复实时");
        const QRectF tr(pr.right() - fm.horizontalAdvance(tip) - 18, pr.top() + 8, fm.horizontalAdvance(tip) + 10, fm.height() + 6);
        p.fillRect(tr, QColor(200, 120, 0, 190));
        p.setPen(Qt::white);
        p.drawText(tr, Qt::AlignCenter, tip);
    }

    // 6. 十字线 + 悬停数值
    if (m_hasHover && pr.contains(m_hover)) {
        const double t = left + (m_hover.x() - pr.left()) / pr.width() * m_window;
        p.setPen(QPen(QColor(255, 255, 255, 110), 1, Qt::DashLine));
        p.drawLine(QPointF(m_hover.x(), pr.top()), QPointF(m_hover.x(), pr.bottom()));

        QStringList lines;
        QVector<int> chs;
        lines << QStringLiteral("t = %1 s").arg(t, 0, 'f', 3);
        chs << -1;
        for (int ch = 0; ch < nch; ++ch) {
            if (!channelVisible(ch))
                continue;
            const Series &s = m_store->series(ch);
            if (s.empty())
                continue;
            auto it = lowerX(s, t);
            if (it == s.end())
                --it;
            else if (it != s.begin() && (t - std::prev(it)->x()) < (it->x() - t))
                --it;
            lines << QStringLiteral("%1: %2").arg(channelName(ch)).arg(it->y(), 0, 'g', 6);
            chs << ch;
        }
        int w = 0;
        for (const QString &l : std::as_const(lines))
            w = qMax(w, fm.horizontalAdvance(l));
        const int lh = fm.height() + 1;
        QRectF box(m_hover.x() + 12, m_hover.y() + 12, w + 12, lh * lines.size() + 8);
        if (box.right() > pr.right())
            box.moveRight(m_hover.x() - 12);
        if (box.bottom() > pr.bottom())
            box.moveBottom(m_hover.y() - 12);
        p.fillRect(box, QColor(0, 0, 0, 190));
        for (int i = 0; i < lines.size(); ++i) {
            p.setPen(chs[i] < 0 ? QColor(Qt::white) : channelColor(chs[i]));
            p.drawText(QRectF(box.left() + 6, box.top() + 4 + i * lh, w + 4, lh), Qt::AlignVCenter, lines[i]);
        }
    }
}

void PlotWidget::wheelEvent(QWheelEvent *event)
{
    const int dy = event->angleDelta().y();
    if (dy == 0)
        return;
    const double factor = dy > 0 ? 1 / 1.25 : 1.25;
    const double newWindow = qBound(0.05, m_window * factor, 3600.0);
    if (m_paused) {
        // 以光标所在时间为中心缩放
        const QRectF pr = plotRect();
        const double fx = qBound(0.0, (event->position().x() - pr.left()) / pr.width(), 1.0);
        const double left = m_pausedRight - m_window;
        const double tCursor = left + fx * m_window;
        m_pausedRight = tCursor - fx * newWindow + newWindow;
    }
    setWindowSeconds(newWindow);
    update();
    event->accept();
}

void PlotWidget::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && plotRect().contains(event->pos())) {
        setPaused(true);
        m_dragging = true;
        m_dragStart = event->pos();
        m_dragRight0 = m_pausedRight;
        setCursor(Qt::ClosedHandCursor);
    }
}

void PlotWidget::mouseMoveEvent(QMouseEvent *event)
{
    m_hover = event->pos();
    m_hasHover = true;
    if (m_dragging) {
        const double dx = event->pos().x() - m_dragStart.x();
        m_pausedRight = m_dragRight0 - dx / plotRect().width() * m_window;
    }
    update();
}

void PlotWidget::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && m_dragging) {
        m_dragging = false;
        unsetCursor();
    }
}

void PlotWidget::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        m_dragging = false;
        unsetCursor();
        setPaused(false);
    }
}

void PlotWidget::leaveEvent(QEvent *)
{
    m_hasHover = false;
    update();
}
