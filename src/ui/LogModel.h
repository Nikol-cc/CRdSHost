#pragma once

#include <QAbstractTableModel>
#include <QSortFilterProxyModel>
#include <QVector>

#include "core/Types.h"

// 内存中的日志表（界面线程），超过上限时从头部批量丢弃
class LogModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column { ColTime = 0, ColLevel, ColSource, ColText, ColCount };

    explicit LogModel(int maxRows = 100000, QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

    void append(const QVector<LogEntry> &batch);
    void clear();
    const LogEntry &entry(int row) const { return m_rows[row]; }

private:
    QVector<LogEntry> m_rows;
    int m_maxRows;
};

// 按级别 / 来源 / 关键字过滤
class LogFilterProxy : public QSortFilterProxyModel {
    Q_OBJECT
public:
    using QSortFilterProxyModel::QSortFilterProxyModel;

    void setMinLevel(int level);
    void setSourceFilter(const QString &source);   // 空 = 全部
    void setKeyword(const QString &keyword);

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const override;

private:
    int m_minLevel = 0;
    QString m_source;
    QString m_keyword;
};
