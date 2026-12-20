#pragma once

#include "ai/ChatPlan.h"
#include "io/BatchExport.h"

#include <QDockWidget>
#include <QJsonArray>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QUrl>

#include <functional>

class QLabel;
class QComboBox;
class QLineEdit;
class QNetworkReply;
class QPlainTextEdit;
class QPushButton;
class QResizeEvent;

namespace graph3d {

class AiChatDock : public QDockWidget
{
    Q_OBJECT

public:
    struct Context {
        io::ModelSource source;
        int selected = 0;
        bool available = true;
    };

    using ReadContext = std::function<Context()>;
    using Apply = std::function<bool(const document::Document&, std::uint64_t, int)>;
    using ChooseDirectory = std::function<QString()>;

    AiChatDock(QWidget* parent, ReadContext read, Apply apply, ChooseDirectory choose = {},
               QUrl endpoint = QUrl("https://api.openai.com/v1/responses"));
    void invalidate();
    void resetConversation();
    void updateAvailability(bool available, std::uint64_t revision);

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    void send();
    void loadModels();
    void startRequest(QNetworkReply* reply);
    void showModels(const QJsonObject& response);
    bool checkKey(const QString& key);
    void receive(QNetworkReply* reply);
    void confirm();
    void discard();
    void append(const QString& speaker, const QString& text);
    void remember(const char* role, const QString& text);
    void clearProposal();
    void refresh();
    void updatePreview();

    ReadContext read_;
    Apply apply_;
    ChooseDirectory choose_;
    QUrl endpoint_;
    QNetworkAccessManager network_;
    QPointer<QNetworkReply> reply_;
    QByteArray response_;
    bool responseTooLarge_ = false;
    bool available_ = true;
    std::optional<Context> context_;
    std::optional<ai::ModelProposal> modelProposal_;
    std::optional<ai::ExportProposal> exportProposal_;
    QJsonArray conversation_;
    QLineEdit* key_;
    QComboBox* model_;
    QPushButton* loadModels_;
    QPlainTextEdit* transcript_;
    QPlainTextEdit* prompt_;
    QLabel* preview_ = nullptr;
    QLabel* report_;
    QPushButton* send_;
    QPushButton* cancel_;
    QPushButton* applyButton_;
    QPushButton* discardButton_;
};

}  // namespace graph3d
