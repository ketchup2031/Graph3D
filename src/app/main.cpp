#include "gui/DocumentWindow.h"
#include "gui/InterfaceLanguage.h"

#include <QApplication>
#include <QIcon>
#include <QTimer>

#include <cstdio>

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("Graph3D"));
    QApplication::setApplicationVersion(QStringLiteral(GRAPH3D_VERSION));
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/resources/icons/graph3d.png")));

    const graph3d::InterfaceLanguage language(graph3d::preferredLanguage());
    graph3d::DocumentWindow window;
    window.show();
    const auto args = app.arguments();
    if (args.size() == 3 && args[1] == QStringLiteral("--verify-installation")) {
        QTimer::singleShot(0, &window, [&app, &window, path = args[2]] {
            if (!window.openDocument(path)) { app.exit(1); return; }
            // Let the rendering widget display a frame before reporting success.
            QTimer::singleShot(1000, &window, [&app, &window] {
                if (!window.isVisible()) { app.exit(1); return; }
                std::fputs("Graph3D: example loaded and window shown.\n", stdout);
                app.exit(0);
            });
        });
        return app.exec();
    }
    if (app.arguments().size() > 1) {
        window.openDocument(app.arguments().at(1));
    }
    QTimer::singleShot(0, &window, &graph3d::DocumentWindow::offerRecovery);
    return app.exec();
}
