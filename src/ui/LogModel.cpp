#include "ui/LogModel.h"

#include <QBrush>
#include <QColor>

LogModel::LogModel(int maxRows, QObject *parent) : QAbstractTableModel(parent), m_maxRows(maxRows)
{
}

int LogModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_rows.size();
}

int LogModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : ColCount;
}

QVariant LogModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_rows.size())
        return {};
    const LogEntry &e = m_rows[index.row()];

    if (role == Qt::DisplayRole) {
        switch (index.column()) {
        case ColTime:   return formatTime(e.timeMs);
        case ColLevel:  return levelName(e.level);
        case ColSource: return e.source;
        case ColText:   return e.text;
        default:        return {};
        }
    }
    if (role == Qt::ForegroundRole) {
        switch (e.level) {
        case LogLevel::Debug: return QBrush(QColor(130, 130, 130));
        case LogLevel::Warn:  return QBrush(QColor(200, 120, 0));
        case LogLevel::Error: return QBrush(QColor(210, 40, 40));
        default:              return {};
        }
    }
    if (role == Qt::ToolTipRole && index.column() == ColText)
        return e.text;
    return {};
}

QVariant LogModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return {};
    switch (section) {
    case ColTime:   return QString::fromUtf8("时间");
    case ColLevel:  return QString::fromUtf8("级别");
    case ColSource: return QString::fromUtf8("来源");
    case ColText:   return QString::fromUtf8("内容");
    default:        return {};
    }
}

void LogModel::append(const QVector<LogEntry> &batch)
{
    if (batch.isEmpty())
        return;
    QVector<LogEntry> incoming = batch;
    if (incoming.size() > m_maxRows)
        incoming = incoming.mid(incoming.size() - m_maxRows);

    const int overflow = m_rows.size() + incoming.size() - m_maxRows;
    if (overflow > 0) {
        // 多删 10%，避免每次追加都触发一次头部删除
        const int drop = qMin(m_rows.size(), overflow + m_maxRows / 10);
        if (drop > 0) {
            beginRemoveRows(QModelIndex(), 0, drop - 1);
            m_rows.remove(0, drop);
            endRemoveRows();
        }
    }
    const int first = m_rows.size();
    beginInsertRows(QModelIndex(), first, first + incoming.size() - 1);
    m_rows += incoming;
    endInsertRows();
}

void LogModel::clear()
{
    beginResetModel();
    m_rows.clear();
    endResetModel();
}

void LogFilterProxy::setMinLevel(int level)
{
    m_minLevel = level;
    invalidateFilter();
}

void LogFilterProxy::setSourceFilter(const QString &source)
{
    m_source = source;
    invalidateFilter();
}

void LogFilterProxy::setKeyword(const QString &keyword)
{
    m_keyword = keyword.trimmed();
    invalidateFilter();
}

bool LogFilterProxy::filterAcceptsRow(int sourceRow, const QModelIndex &) const
{
    const auto *model = static_cast<const LogModel *>(sourceModel());
    const LogEntry &e = model->entry(sourceRow);
    if (int(e.level) < m_minLevel)
        return false;
    if (!m_source.isEmpty() && e.source != m_source)
        return false;
    if (!m_keyword.isEmpty() && !e.text.contains(m_keyword, Qt::CaseInsensitive))
        return false;
    return true;
}
