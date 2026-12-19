// Media keys and desktop applets (MPRIS2), and the single instance.
#pragma once
#include <QDBusAbstractAdaptor>
#include <QDBusConnection>
#include <QDBusObjectPath>
#include <QStringList>
#include <QVariantMap>

#include "app/controller.h"
#include "app/covers.h"

namespace offbeat {

class Mpris : public QObject {
    Q_OBJECT
public:
    Mpris(Controller& controller, Covers& covers, QObject* parent);
    void set_volume(double v);  // the volume has changed

    Controller& controller;
    Covers& covers;
    double volume = 0.7;

signals:
    void raise_requested();
    void quit_requested();
    void open_requested(const QStringList& uris);
    void volume_requested(double v);
    void play_anything();

private:
    void notify(const QStringList& properties);
};

class MprisRoot : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.mpris.MediaPlayer2")
    Q_PROPERTY(bool CanQuit READ yes)
    Q_PROPERTY(bool CanRaise READ yes)
    Q_PROPERTY(bool HasTrackList READ no)
    Q_PROPERTY(QString Identity READ identity)
    Q_PROPERTY(QString DesktopEntry READ identity)
    Q_PROPERTY(QStringList SupportedUriSchemes READ schemes)
    Q_PROPERTY(QStringList SupportedMimeTypes READ types)
public:
    explicit MprisRoot(Mpris* m) : QDBusAbstractAdaptor(m), m_(m) {}
    bool yes() const { return true; }
    bool no() const { return false; }
    QString identity() const { return "offbeat"; }
    QStringList schemes() const { return {"file"}; }
    QStringList types() const {  // as in packaging/offbeat.desktop
        return {"audio/mpeg", "audio/flac", "audio/x-flac", "audio/wav", "audio/x-wav", "audio/vnd.wave", "audio/ogg", "audio/x-vorbis+ogg",
                "audio/opus", "audio/x-opus+ogg", "audio/mp4", "audio/x-m4a", "audio/x-m4b", "audio/x-ms-wma", "audio/x-ape",
                "audio/x-wavpack", "audio/aiff", "audio/x-aiff", "audio/x-musepack", "audio/x-tta", "audio/x-dsf"};
    }
public slots:
    void Raise() { emit m_->raise_requested(); }
    void Quit() { emit m_->quit_requested(); }

private:
    Mpris* m_;
};

class MprisPlayer : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.mpris.MediaPlayer2.Player")
    Q_PROPERTY(QString PlaybackStatus READ status)
    Q_PROPERTY(QString LoopStatus READ loop WRITE set_loop)
    Q_PROPERTY(double Rate READ one WRITE ignore)
    Q_PROPERTY(double MinimumRate READ one)
    Q_PROPERTY(double MaximumRate READ one)
    Q_PROPERTY(bool Shuffle READ shuffle WRITE set_shuffle)
    Q_PROPERTY(QVariantMap Metadata READ metadata)
    Q_PROPERTY(double Volume READ volume WRITE set_volume)
    Q_PROPERTY(qlonglong Position READ position)
    Q_PROPERTY(bool CanGoNext READ has_song)
    Q_PROPERTY(bool CanGoPrevious READ has_song)
    Q_PROPERTY(bool CanPlay READ yes)
    Q_PROPERTY(bool CanPause READ has_song)
    Q_PROPERTY(bool CanSeek READ has_song)
    Q_PROPERTY(bool CanControl READ yes)
public:
    explicit MprisPlayer(Mpris* m);
    QString status() const;
    QString loop() const;
    void set_loop(const QString& s);
    double one() const { return 1; }
    void ignore(double) {}
    bool shuffle() const { return c_.shuffle(); }
    void set_shuffle(bool on) { c_.set_shuffle(on); }
    QVariantMap metadata() const;
    double volume() const { return m_->volume; }
    void set_volume(double v) { emit m_->volume_requested(v); }
    qlonglong position() const { return static_cast<qlonglong>(c_.position() * 1e6); }
    bool has_song() const { return c_.index() >= 0; }
    bool yes() const { return true; }
public slots:
    void Next() { c_.next(); }
    void Previous() { c_.previous(); }
    void Pause() { c_.pause(); }
    void PlayPause();
    void Stop();
    void Play();
    void Seek(qlonglong offset);
    void SetPosition(const QDBusObjectPath& track, qlonglong position);
    void OpenUri(const QString& uri) { emit m_->open_requested({uri}); }
signals:
    void Seeked(qlonglong Position);

private:
    QDBusObjectPath track_path() const;
    Mpris* m_;
    Controller& c_;
};

// The running offbeat: a second start hands over its files and leaves.
class Instance : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "io.github.udaykiriti.offbeat")
public:
    bool claim();  // false: another one is running; true also when there is no session bus
    static bool hand_over(const QStringList& uris);
public slots:
    Q_SCRIPTABLE void Open(const QStringList& uris, const QString& activation_token);
signals:
    void opened(const QStringList& uris);
};

QString to_uri(const std::string& path);   // percent-encoded bytes, whatever the encoding of the name
std::string from_uri(const QString& uri);  // "" if it is no local file

}  // namespace offbeat
