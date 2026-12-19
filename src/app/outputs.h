// Notices whether music comes out of headphones or speakers, by asking the sound server through `pactl`.
#pragma once
#include <QObject>
#include <QProcess>
#include <QTimer>
#include <optional>

namespace offbeat {

enum class Output { speakers, headphones };

// From `pactl -f json info` and `pactl -f json list sinks`; nothing if they make no sense.
std::optional<Output> output_kind(const QByteArray& info, const QByteArray& sinks);

class Outputs : public QObject {
    Q_OBJECT
public:
    explicit Outputs(QObject* parent = nullptr);
    ~Outputs() override;

signals:
    void changed(offbeat::Output now);  // also once at the start; never without pactl

private:
    void ask();
    QProcess events_, question_;
    QTimer soon_, again_;
    QByteArray info_;
    std::optional<Output> last_;
};

}  // namespace offbeat
