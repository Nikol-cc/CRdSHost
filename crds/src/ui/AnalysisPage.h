// 分析看板（规格书 3.7）：原始光电波形、降噪+拟合对比、残差、衰荡时间时序、浓度时序、光学参数面板，
// 另加吸收谱（扫描模式）。各视图是可拖动的停靠窗口，布局保存在 QSettings；全部视图可一键导出 PNG。
#pragma once

#include "engine/CrdsEngine.h"

#include <QMainWindow>
#include <QMap>

#include <memory>

class FramePlotWidget;
class QLabel;

class AnalysisPage : public QMainWindow {
    Q_OBJECT
public:
    explicit AnalysisPage(QWidget *parent = nullptr);
    ~AnalysisPage() override;

    void showFrame(const std::shared_ptr<const crds::DisplayFrame> &f);
    void addRows(const QVector<crds::FitRow> &rows);
    void showSpectrum(const QVector<crds::GroupRow> &pts, double conc, double concKalman);
    void showStats(const crds::EngineStats &s);
    void clearSeries();
    bool exportAll(const QString &dir, QString *err);

private:
    void setValue(const QString &key, const QString &text);
    void restoreDefaultLayout();

    FramePlotWidget *m_raw;
    FramePlotWidget *m_fit;
    FramePlotWidget *m_resid;
    FramePlotWidget *m_tau;
    FramePlotWidget *m_conc;
    FramePlotWidget *m_spec;
    int m_sRaw, m_sFitData, m_sFitModel, m_sResid, m_sTau, m_sTauBad, m_sConc, m_sConcK, m_sSpec, m_sSpecFit;
    QMap<QString, QLabel *> m_values;
    qint64 m_t0Ms = 0;  // 时序横轴零点（第一条数据的本机时间）
    QByteArray m_defaultState;
};
