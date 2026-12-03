// 离线批量分析页（规格书 3.6-4，S2.7b）：选文件 / 文件夹、参数、进度条和取消、结果表、导出 Excel。
// 分析在 crds::batch::BatchRunner 的后台线程里运行；界面用定时器轮询进度和结果，工作线程不碰界面对象。
// 拟合区间、去毛刺、物理参数（腔长、样品、kPeak、分组大小）、卡尔曼取自参数页（开始分析时读取），
// 本页只单独设置叠加平均条数、R² 门限、τ0 和文件属性覆盖。文件约定见 docs/batch-analysis.md。
#pragma once

#include "engine/BatchAnalysis.h"
#include "engine/BatchRunner.h"

#include <QWidget>

#include <functional>
#include <memory>
#include <string>
#include <vector>

class QCheckBox;
class QDoubleSpinBox;
class QLabel;
class QListWidget;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QTableWidget;
class QTabWidget;
class QTimer;

class BatchPage : public QWidget {
    Q_OBJECT
public:
    using ParamsProvider = std::function<crds::ProcParams()>;

    explicit BatchPage(QWidget *parent = nullptr);
    ~BatchPage() override;  // 分析进行中时先取消并等待后台线程结束

    // 设置参数页的读取函数，并立即取一次 R² 门限和 τ0 作为本页初值
    void setParamsProvider(ParamsProvider provider);
    bool busy() const;

signals:
    // 转给工作台日志：level 0 DEBUG / 1 INFO / 2 WARN / 3 ERROR
    void logMessage(int level, const QString &text);

private:
    void addFiles();
    void addFolder();
    void removeSelected();
    void clearFiles();
    void appendPaths(const std::vector<std::string> &paths);
    void pullFromParamPage();
    crds::batch::BatchParams currentParams() const;
    void startBatch();
    void cancelBatch();
    void poll();
    void showResult();
    void exportExcel();
    void updateUi();

    ParamsProvider m_provider;
    std::vector<std::string> m_paths;  // UTF-8 路径，与 m_fileList 的行一一对应

    QListWidget *m_fileList;
    QCheckBox *m_recursive;
    QPushButton *m_bAddFiles;
    QPushButton *m_bAddFolder;
    QPushButton *m_bRemove;
    QPushButton *m_bClear;
    QSpinBox *m_averages;
    QDoubleSpinBox *m_r2;
    QDoubleSpinBox *m_tau0;
    QPushButton *m_bPull;
    QDoubleSpinBox *m_dtOverride;   // µs，0 = 按文件
    QSpinBox *m_preTrigOverride;    // -1 = 按文件
    QSpinBox *m_recLenOverride;     // 0 = 按文件
    QPushButton *m_bStart;
    QPushButton *m_bCancel;
    QPushButton *m_bExport;
    QProgressBar *m_progress;
    QLabel *m_status;
    QTabWidget *m_resultTabs;
    QPlainTextEdit *m_summary;
    QTableWidget *m_tFiles;
    QTableWidget *m_tRows;
    QTableWidget *m_tGroups;
    QTimer *m_timer;

    std::unique_ptr<crds::batch::BatchRunner> m_runner;
    std::unique_ptr<crds::batch::BatchResult> m_result;  // 最近一批的结果（导出用）
    crds::batch::BatchParams m_resultParams;             // 这一批使用的参数（导出写进汇总表）
    QString m_lastDir;
};
