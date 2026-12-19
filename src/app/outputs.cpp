#include "app/outputs.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace offbeat {

// shortcut: follows the default output, look up offbeat's own stream if people send it elsewhere by hand
std::optional<Output> output_kind(const QByteArray& info, const QByteArray& sinks) {
    const QJsonValue name = QJsonDocument::fromJson(info).object()["default_sink_name"];
    const auto says_headphones = [](const QString& s) {
        for (const char* word : {"headphone", "headset", "hands-free", "handsfree", "earbud", "earpiece"})
            if (s.contains(QLatin1String(word), Qt::CaseInsensitive)) return true;
        return false;
    };
    for (const QJsonValue& v : QJsonDocument::fromJson(sinks).array()) {
        const QJsonObject sink = v.toObject(), about = sink["properties"].toObject();
        if (!name.isString() || sink["name"] != name) continue;
        const QString form = about["device.form_factor"].toString(), port = sink["active_port"].toString();
        if (!form.isEmpty() && form != "internal") return says_headphones(form) ? Output::headphones : Output::speakers;
        for (const QJsonValue& p : sink["ports"].toArray())
            if (p["name"] == port && says_headphones(p["type"].toString())) return Output::headphones;
        return says_headphones(port) || says_headphones(name.toString()) ? Output::headphones : Output::speakers;
    }
    return {};
}

Outputs::Outputs(QObject* parent) : QObject(parent) {
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("LC_ALL", "C");
    for (QProcess* p : {&events_, &question_}) {
        p->setProcessEnvironment(env);
        p->setProgram("pactl");
        p->setStandardErrorFile(QProcess::nullDevice());
    }
    events_.setArguments({"subscribe"});
    soon_.setSingleShot(true);
    again_.setSingleShot(true);
    connect(&events_, &QProcess::readyReadStandardOutput, this, [this] {
        while (events_.canReadLine()) {
            const QByteArray line = events_.readLine();
            if ((line.contains(" on sink #") || line.contains(" on server") || line.contains(" on card #")) && !soon_.isActive()) soon_.start(200);
        }
    });
    connect(&events_, &QProcess::finished, this, [this] { again_.start(5000); });  // the sound server was restarted
    connect(&again_, &QTimer::timeout, this, [this] {
        events_.start(QIODevice::ReadOnly);
        soon_.start(200);
    });
    connect(&soon_, &QTimer::timeout, this, &Outputs::ask);
    connect(&question_, &QProcess::finished, this, [this](int code) {
        const QByteArray answer = question_.readAllStandardOutput();
        if (code != 0) return info_.clear();
        if (info_.isEmpty()) {
            info_ = answer;
            question_.setArguments({"-f", "json", "list", "sinks"});
            return question_.start(QIODevice::ReadOnly);
        }
        const auto now = output_kind(std::exchange(info_, {}), answer);
        if (now && now != last_) emit changed(*(last_ = now));
    });
    events_.start(QIODevice::ReadOnly);
    ask();
}

Outputs::~Outputs() {
    for (QProcess* p : {&events_, &question_}) {
        p->disconnect(this);
        p->kill();
        p->waitForFinished(500);
    }
}

void Outputs::ask() {
    if (question_.state() != QProcess::NotRunning) return soon_.start(200);
    question_.setArguments({"-f", "json", "info"});
    question_.start(QIODevice::ReadOnly);
}

}  // namespace offbeat
