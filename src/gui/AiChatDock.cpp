#include "gui/AiChatDock.h"

#include "gui/InterfaceLanguage.h"
#include "gui/UserPreferences.h"

#include <Standard_Failure.hxx>

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QScrollBar>
#include <QTextCursor>
#include <QVBoxLayout>

namespace graph3d {
namespace {

constexpr qsizetype replyLimit = 1024 * 1024;
constexpr qsizetype promptLimit = 6000;

bool safeKey(const QString& key)
{
    if (key.isEmpty() || key.size() > 1024) { return false; }
    for (const auto c : key) {
        if (c.unicode() <= 32 || c.unicode() >= 127) { return false; }
    }
    return true;
}

QNetworkRequest openAiRequest(const QUrl& endpoint, const QString& key)
{
    QNetworkRequest request(endpoint);
    request.setRawHeader("Authorization", QByteArray("Bearer ") + key.toLatin1());
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(60000);
    return request;
}

bool likelyToolModel(const QString& id)
{
    static const QRegularExpression families(
        QStringLiteral(R"(^(gpt-[45](?:[.-]|$)|o[134](?:-|$)|codex-mini(?:-|$)))"));
    static const QRegularExpression specialized(
        QStringLiteral(R"((?:^|-)(?:audio|realtime|transcribe|tts|search|image|deep-research|moderation)(?:-|$))"));
    return id.size() <= 128 && families.match(id).hasMatch() && !specialized.match(id).hasMatch();
}

}  // namespace

AiChatDock::AiChatDock(QWidget* parent, ReadContext read, Apply apply, ChooseDirectory choose, QUrl endpoint)
    : QDockWidget(parent), read_(std::move(read)), apply_(std::move(apply)),
      choose_(std::move(choose)), endpoint_(std::move(endpoint))
{
    setWindowTitle(tr("AI chat"));
    setObjectName("aiChatDock");
    setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    auto* body = new QWidget(this);
    auto* layout = new QVBoxLayout(body);
    auto* connection = new QHBoxLayout;
    key_ = new QLineEdit(body);
    key_->setObjectName("aiApiKey");
    key_->setEchoMode(QLineEdit::Password);
    key_->setPlaceholderText(tr("OpenAI API key"));
    key_->setAccessibleName(tr("OpenAI API key"));
    key_->setToolTip(tr("The key stays in this session. You can also set OPENAI_API_KEY before starting Graph3D."));
    key_->setMaxLength(1024);
    key_->setText(qEnvironmentVariable("OPENAI_API_KEY"));
    model_ = new QComboBox(body);
    model_->setObjectName("aiModel");
    model_->setAccessibleName(tr("API model"));
    model_->setEditable(true);
    model_->setInsertPolicy(QComboBox::NoInsert);
    model_->lineEdit()->setMaxLength(128);
    model_->setEditText(userSettings().value("assistant/model", "gpt-4.1-mini").toString());
    model_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    model_->setMinimumContentsLength(12);
    connection->addWidget(key_, 1);
    loadModels_ = new QPushButton(tr("Load models"), body);
    loadModels_->setObjectName("aiLoadModels");
    connection->addWidget(loadModels_);
    layout->addLayout(connection);
    auto* models = new QHBoxLayout;
    models->addWidget(new QLabel(tr("API model"), body));
    models->addWidget(model_, 1);
    layout->addLayout(models);
    auto* dataNote = new QLabel(tr("Sending shares your prompt and the current operation parameters with OpenAI."), body);
    dataNote->setWordWrap(true);
    layout->addWidget(dataNote);
    transcript_ = new QPlainTextEdit(body);
    transcript_->setObjectName("aiTranscript");
    transcript_->setReadOnly(true);
    transcript_->setMaximumBlockCount(400);
    layout->addWidget(transcript_, 1);
    preview_ = new QLabel(body);
    preview_->setObjectName("aiPreview");
    preview_->setAlignment(Qt::AlignCenter);
    preview_->setMinimumSize(1, 1);
    preview_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    preview_->setMaximumHeight(210);
    layout->addWidget(preview_, 1);
    report_ = new QLabel(body);
    report_->setWordWrap(true);
    report_->setTextFormat(Qt::PlainText);
    report_->setObjectName("aiStatus");
    layout->addWidget(report_);
    auto* review = new QHBoxLayout;
    applyButton_ = new QPushButton(tr("Apply"), body);
    applyButton_->setObjectName("aiApply");
    discardButton_ = new QPushButton(tr("Discard proposal"), body);
    discardButton_->setObjectName("aiDiscard");
    review->addWidget(applyButton_);
    review->addWidget(discardButton_);
    layout->addLayout(review);
    prompt_ = new QPlainTextEdit(body);
    prompt_->setObjectName("aiPrompt");
    prompt_->setAccessibleName(tr("Modeling request"));
    prompt_->setPlaceholderText(tr("Describe a part, a change, or an export…"));
    prompt_->setFixedHeight(64);
    layout->addWidget(prompt_);
    auto* controls = new QHBoxLayout;
    send_ = new QPushButton(tr("Send"), body);
    send_->setObjectName("aiSend");
    cancel_ = new QPushButton(tr("Cancel request"), body);
    cancel_->setObjectName("aiCancel");
    controls->addWidget(send_);
    controls->addWidget(cancel_);
    layout->addLayout(controls);
    setWidget(body);
    connect(send_, &QPushButton::clicked, this, &AiChatDock::send);
    connect(loadModels_, &QPushButton::clicked, this, &AiChatDock::loadModels);
    connect(key_, &QLineEdit::textChanged, this, [this] {
        model_->clear();
        model_->setEditText(userSettings().value("assistant/model", "gpt-4.1-mini").toString());
        if (auto* running = reply_.data(); running && running->operation() == QNetworkAccessManager::GetOperation) {
            reply_.clear();
            running->abort();
            response_.clear();
            report_->clear();
        }
        refresh();
    });
    connect(cancel_, &QPushButton::clicked, this, [this] {
        if (auto* canceled = reply_.data()) {
            reply_.clear();
            canceled->abort();
            context_.reset();
            report_->setText(tr("Request canceled."));
            refresh();
        }
    });
    connect(applyButton_, &QPushButton::clicked, this, &AiChatDock::confirm);
    connect(discardButton_, &QPushButton::clicked, this, &AiChatDock::discard);
    connect(prompt_, &QPlainTextEdit::textChanged, this, &AiChatDock::refresh);
    refresh();
}

bool AiChatDock::checkKey(const QString& key)
{
    if (key.startsWith("agt_")) {
        report_->setText(tr("This looks like a Codex token. Use an OpenAI Platform API key for the built-in chat."));
        return false;
    }
    if (!safeKey(key)) {
        report_->setText(tr("Enter your OpenAI Platform API key."));
        return false;
    }
    return true;
}

void AiChatDock::loadModels()
{
    if (reply_ || modelProposal_ || exportProposal_) { return; }
    const auto key = key_->text().trimmed();
    if (!checkKey(key)) { return; }
    auto endpoint = endpoint_;
    endpoint.setPath(endpoint.path().section('/', 0, -2) + "/models");
    report_->setText(tr("Loading models from OpenAI…"));
    startRequest(network_.get(openAiRequest(endpoint, key)));
}

void AiChatDock::startRequest(QNetworkReply* started)
{
    response_.clear();
    responseTooLarge_ = false;
    reply_ = started;
    connect(started, &QNetworkReply::readyRead, this, [this, started] {
        if (started != reply_) { return; }
        response_ += started->readAll();
        if (response_.size() > replyLimit) {
            responseTooLarge_ = true;
            started->abort();
        }
    });
    connect(started, &QNetworkReply::finished, this, [this, started] { receive(started); });
    refresh();
}

void AiChatDock::showModels(const QJsonObject& response)
{
    if (!response.value("data").isArray()) { throw std::invalid_argument("OpenAI returned an invalid model list."); }
    QStringList names;
    for (const auto entry : response.value("data").toArray()) {
        const auto id = entry.toObject().value("id").toString();
        if (likelyToolModel(id)) { names.append(id); }
    }
    names.removeDuplicates();
    names.sort();
    const auto previous = model_->currentText().trimmed();
    model_->clear();
    model_->addItems(names);
    if (names.contains(previous) || names.isEmpty()) { model_->setEditText(previous); }
    else if (names.contains("gpt-4.1-mini")) { model_->setCurrentText("gpt-4.1-mini"); }
    report_->setText(names.isEmpty() ? tr("No suggested CAD chat models were listed. You can enter a model ID manually.")
                                    : tr("Available models loaded. Select a model and send a message."));
}

void AiChatDock::send()
{
    if (reply_ || modelProposal_ || exportProposal_) { return; }
    auto current = read_();
    if (!current.available) { return; }
    const auto message = prompt_->toPlainText().trimmed();
    const auto model = model_->currentText().trimmed();
    const auto key = key_->text().trimmed();
    if (message.isEmpty()) { return; }
    if (!checkKey(key)) { return; }
    if (message.size() > promptLimit || model.isEmpty()) {
        report_->setText(tr("Enter a model name and a request of up to 6000 characters."));
        return;
    }
    if (message.contains(key)) {
        report_->setText(tr("Remove the API key from the message."));
        return;
    }
    auto messages = conversation_;
    messages.append(QJsonObject{{"role", "user"}, {"content", message}});
    try {
        const auto body = ai::request(model, messages, current.source.document, current.selected);
        auto request = openAiRequest(endpoint_, key);
        request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        current.source.document.clearHistory();
        context_ = std::move(current);
        startRequest(network_.post(request, QJsonDocument(body).toJson(QJsonDocument::Compact)));
        userSettings().setValue("assistant/model", model);
        remember("user", message);
        append(tr("You"), message);
        prompt_->clear();
        report_->setText(tr("Waiting for OpenAI…"));
    } catch (const std::exception& error) {
        report_->setText(localizedDiagnostic(error.what()));
    }
    refresh();
}

void AiChatDock::receive(QNetworkReply* reply)
{
    reply->deleteLater();
    if (reply_ != reply) { return; }
    reply_.clear();
    response_ += reply->readAll();
    const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const bool listing = reply->operation() == QNetworkAccessManager::GetOperation;
    try {
        if (responseTooLarge_ || response_.size() > replyLimit) {
            throw std::invalid_argument("OpenAI returned too much data.");
        }
        if (reply->error() != QNetworkReply::NoError || status != 200) {
            const auto code = QJsonDocument::fromJson(response_).object().value("error").toObject().value("code").toString();
            if (status == 401) {
                report_->setText(tr("OpenAI rejected the key (401). Check the API key in OpenAI Platform."));
            } else if (code == "model_not_found") {
                report_->setText(tr("This key cannot use the selected model. Load the model list and choose another."));
            } else if (status == 403) {
                report_->setText(tr("The API key is missing the permissions for this request (403)."));
            } else if (code == "insufficient_quota") {
                report_->setText(tr("The OpenAI API project has no available quota. Check API billing."));
            } else {
                report_->setText(status ? tr("OpenAI request failed (HTTP %1).").arg(status)
                                      : tr("Could not reach OpenAI. Check the connection and try again."));
            }
            clearProposal();
            refresh();
            return;
        }
        const auto data = QJsonDocument::fromJson(response_);
        response_.clear();
        if (listing) {
            showModels(data.object());
            refresh();
            return;
        }
        const auto response = ai::parseReply(data.object());
        if (!response.text.isEmpty()) {
            append(tr("Assistant"), response.text);
            remember("assistant", response.text);
        }
        if (response.tool == "apply_operations") {
            modelProposal_ = ai::previewEdits(context_->source.document, response.arguments, context_->selected);
            append(tr("Proposed model changes"), modelProposal_->changes.join('\n'));
            report_->setText(tr("Review the proposal and apply it when ready."));
        } else if (response.tool == "export_variants") {
            exportProposal_ = ai::previewExport(context_->source.document, response.arguments);
            if (!exportProposal_->body && context_->selected) {
                const auto* selected = context_->source.document.find(context_->selected);
                if (selected && io::canProjectBody(*selected)) { exportProposal_->body = context_->selected; }
            }
            const auto& proposal = *exportProposal_;
            auto names = proposal.variants;
            if (names.isEmpty() && !proposal.includeBase) {
                for (const auto& entry : context_->source.document.configuration().variants) { names << QString::fromStdString(entry.first); }
            }
            if (proposal.includeBase || names.isEmpty()) { names.prepend(tr("Base model")); }
            auto plan = tr("STEP and PDF for %1").arg(names.join(", "));
            if (proposal.body) { plan += QStringLiteral(" · #%1").arg(proposal.body); }
            append(tr("Proposed export"), plan);
            report_->setText(tr("Choose an output folder to export."));
        } else {
            report_->clear();
            clearProposal();
        }
    } catch (const Standard_Failure& error) {
        report_->setText(localizedDiagnostic(error.GetMessageString()));
        clearProposal();
    } catch (const std::exception& error) {
        report_->setText(localizedDiagnostic(error.what()));
        clearProposal();
    }
    refresh();
}

void AiChatDock::confirm()
{
    if (!context_ || (!modelProposal_ && !exportProposal_)) { return; }
    const auto current = read_();
    const auto rev = context_->source.document.revision();
    if (!current.available || current.source.document.revision() != rev) {
        invalidate();
        return;
    }
    if (modelProposal_) {
        // The editor refreshes during apply, which invalidates this dock's
        // current proposal. Move it out before calling back into the editor.
        auto proposal = std::move(*modelProposal_);
        clearProposal();
        if (apply_(proposal.prepared, rev, proposal.previewBody)) {
            const auto text = tr("Applied. Use Undo to revert this group of changes.");
            append(tr("Graph3D"), text);
            remember("assistant", text);
            report_->setText(text);
        } else {
            report_->setText(tr("The model changed. Send the request again."));
        }
        refresh();
        return;
    }
    const auto directory = choose_ ? choose_() : QFileDialog::getExistingDirectory(this, tr("Choose export folder"),
        current.source.path.isEmpty() ? QString{} : QFileInfo(current.source.path).absolutePath());
    if (directory.isEmpty() || !exportProposal_ || !context_) { return; }
    const auto latest = read_();
    if (!latest.available || latest.source.document.revision() != rev) {
        invalidate();
        return;
    }
    const auto proposal = *exportProposal_;
    clearProposal();
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const auto cursor = qScopeGuard([] { QApplication::restoreOverrideCursor(); });
    try {
        const auto results = io::exportVariants(latest.source, directory,
            proposal.variants, proposal.includeBase, proposal.body);
        QStringList lines;
        for (const auto value : results.value("variants").toArray()) {
            const auto item = value.toObject();
            auto name = item.value("variant").toString();
            if (name.isEmpty()) { name = tr("Base model"); }
            if (item.value("status") == "exported") {
                lines << QStringLiteral("%1\n%2\n%3").arg(name, QDir::toNativeSeparators(item.value("step").toString()),
                                                                    QDir::toNativeSeparators(item.value("pdf").toString()));
            } else {
                lines << QStringLiteral("%1 — %2").arg(name, item.value("error").toString());
            }
        }
        const auto summary = tr("Exported %1, failed %2.").arg(results.value("exported").toInt()).arg(results.value("failed").toInt());
        append(tr("Graph3D"), summary + '\n' + lines.join('\n'));
        remember("assistant", summary);
        report_->setText(summary);
    } catch (const std::exception& error) {
        report_->setText(localizedDiagnostic(error.what()));
    }
    refresh();
}

void AiChatDock::discard()
{
    clearProposal();
    const auto text = tr("Proposal discarded.");
    append(tr("Graph3D"), text);
    remember("assistant", text);
    report_->setText(text);
    refresh();
}

void AiChatDock::invalidate()
{
    const bool pending = context_.has_value() || reply_;
    if (auto* canceled = reply_.data()) {
        reply_.clear();
        canceled->abort();
    }
    clearProposal();
    if (pending) { report_->setText(tr("The model changed. Send the request again.")); }
    refresh();
}

void AiChatDock::resetConversation()
{
    invalidate();
    conversation_ = {};
    transcript_->clear();
    prompt_->clear();
    report_->clear();
}

void AiChatDock::updateAvailability(bool available, std::uint64_t revision)
{
    available_ = available;
    if (context_ && (!available || context_->source.document.revision() != revision)) { invalidate(); }
    else { refresh(); }
}

void AiChatDock::append(const QString& speaker, const QString& text)
{
    transcript_->appendPlainText(speaker + '\n' + text + '\n');
    transcript_->verticalScrollBar()->setValue(transcript_->verticalScrollBar()->maximum());
}

void AiChatDock::remember(const char* role, const QString& text)
{
    conversation_.append(QJsonObject{{"role", role}, {"content", text.left(6000)}});
    while (conversation_.size() > 12) { conversation_.removeFirst(); }
}

void AiChatDock::clearProposal()
{
    context_.reset();
    modelProposal_.reset();
    exportProposal_.reset();
    response_.clear();
}

void AiChatDock::refresh()
{
    const bool reviewing = modelProposal_.has_value() || exportProposal_.has_value();
    applyButton_->setText(exportProposal_ ? tr("Choose folder and export…") : tr("Apply"));
    applyButton_->setVisible(reviewing);
    discardButton_->setVisible(reviewing);
    cancel_->setVisible(reply_);
    loadModels_->setEnabled(available_ && !reviewing && !reply_);
    key_->setEnabled(!reply_ && !reviewing);
    model_->setEnabled(!reply_ && !reviewing);
    send_->setEnabled(available_ && !reviewing && !reply_ && !prompt_->toPlainText().trimmed().isEmpty());
    preview_->setVisible(modelProposal_ && !modelProposal_->preview.isNull());
    updatePreview();
}

void AiChatDock::resizeEvent(QResizeEvent* event)
{
    QDockWidget::resizeEvent(event);
    updatePreview();
}

void AiChatDock::updatePreview()
{
    if (!preview_) { return; }
    if (modelProposal_ && !modelProposal_->preview.isNull() && preview_->width() > 1) {
        preview_->setPixmap(QPixmap::fromImage(modelProposal_->preview.scaled(
            preview_->size().boundedTo(QSize(preview_->width(), 210)), Qt::KeepAspectRatio, Qt::SmoothTransformation)));
    } else {
        preview_->clear();
    }
}

}  // namespace graph3d
