// 参数页：采集、预处理、拟合报警、物理常量、仿真、存储（规格书 3.2-3、3.4）
// 所有控件按 key 注册，整页参数可以存成 JSON 模板一键调取（规格书 3.4-2）
#pragma once

#include "acq/SimModel.h"
#include "engine/CrdsEngine.h"

#include <QJsonObject>
#include <QMap>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFormLayout;
class QLineEdit;
class QSpinBox;

class ParamPage : public QWidget {
    Q_OBJECT
public:
    explicit ParamPage(QWidget *parent = nullptr);

    crds::AcqConfig acqConfig() const;
    crds::ProcParams procParams() const;
    crds::SimParams simParams() const;
    QString dataRoot() const;
    QString sampleId() const;

    void setTau0us(double tau0_us);  // 空腔标定后回填

    QJsonObject toJson() const;
    void fromJson(const QJsonObject &o);
    void saveSettings() const;   // 存到 QSettings，下次启动恢复
    void loadSettings();

signals:
    void applyRequested();
    void simParamsChanged();     // 仿真参数（含故障注入）改动后立即生效

private:
    QDoubleSpinBox *dbl(QFormLayout *f, const QString &key, const QString &label, double lo, double hi, double val,
                        int decimals, const QString &suffix = QString());
    QSpinBox *integer(QFormLayout *f, const QString &key, const QString &label, int lo, int hi, int val,
                      const QString &suffix = QString());
    QCheckBox *check(QFormLayout *f, const QString &key, const QString &label, bool val);
    QLineEdit *sciEdit(QFormLayout *f, const QString &key, const QString &label, double val);
    double sci(const QString &key) const;
    double d(const QString &key) const;
    int i(const QString &key) const;
    bool b(const QString &key) const;

    void saveTemplate();
    void loadTemplate();

    QMap<QString, QWidget *> m_fields;
    QComboBox *m_edge = nullptr;
    QLineEdit *m_root = nullptr;
    QLineEdit *m_sample = nullptr;
};
