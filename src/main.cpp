#include <QApplication>

#include "core/Types.h"
#include "ui/MainWindow.h"

int main(int argc, char *argv[])
{
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    QCoreApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QCoreApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
#endif
    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("CRdS"));
    QApplication::setApplicationName(QStringLiteral("CRdSHost"));
    QApplication::setStyle(QStringLiteral("Fusion"));

    // 跨线程信号里传递的自定义类型
    qRegisterMetaType<DataFrame>("DataFrame");
    qRegisterMetaType<LogEntry>("LogEntry");

    MainWindow w;
    w.resize(1360, 820);
    w.show();
    return app.exec();
}
