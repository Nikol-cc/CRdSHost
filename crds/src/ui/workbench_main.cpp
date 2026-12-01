// 独立运行的 CRDS 工作台（仿真闭环演示用，不依赖现有 MainWindow）
#include "CrdsWorkbench.h"

#include <QApplication>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("CRdS"));
    QApplication::setApplicationName(QStringLiteral("CRdSWorkbench"));

    CrdsWorkbench w;
    w.setWindowTitle(QString::fromUtf8("CRDS 数据处理与分析系统 — 仿真闭环"));
    w.resize(1400, 900);
    w.show();
    return app.exec();
}
