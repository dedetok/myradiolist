#ifndef MY_WORKER_H
#define MY_WORKER_H

#include <QThread>
#include <QVector>
#include <QUrl>
#include <QMimeDatabase>
#include <QDebug>
#include <vlc/vlc.h>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QObject>
#include <QEventLoop>

struct MyRadio {
    QString country;
    QString city;
    QString radioname;
    QString url_logo;
    QString url_stream;
    QString website;
    bool isLogoURLOk = false;
    bool isStreamURLOk = false;
};

struct VlcCheckState {
    std::atomic<bool> playing{false};
    std::atomic<bool> failed{false};
    std::atomic<bool> ended{false};
};

inline void onVlcLog(void* /*data*/, int level, const libvlc_log_t* ctx, const char* fmt, va_list args) {
    if (level < LIBVLC_WARNING) return;

    char buffer[1024];
    vsnprintf(buffer, sizeof(buffer), fmt, args);
    const QString msg = QString::fromUtf8(buffer);

    const char* module = nullptr;
    libvlc_log_get_context(ctx, &module, nullptr, nullptr);
    const QString modName = module ? QString::fromUtf8(module) : QString();

    if (modName.contains("http", Qt::CaseInsensitive) ||
        msg.contains("HTTP", Qt::CaseInsensitive) ||
        msg.contains("403") || msg.contains("404") || msg.contains("401")) {
        qCritical().noquote() << QString("[VLC HTTP Log] (%1): %2").arg(modName, msg);
    }
}

inline void onVlcEvent(const libvlc_event_t* event, void* userData) {
    auto* state = static_cast<VlcCheckState*>(userData);
    if (!state) return;

    switch (event->type) {
    case libvlc_MediaPlayerPlaying:
        state->playing.store(true, std::memory_order_release);
        break;
    case libvlc_MediaPlayerEndReached:
        state->ended.store(true, std::memory_order_release);
        break;
    case libvlc_MediaPlayerEncounteredError:
        state->failed.store(true, std::memory_order_release);
        break;
    default:
        break;
    }
}

class WorkerCheckRadio : public QThread
{
private:
    const QVector<MyRadio> &m_source;
    int m_start;
    int m_end;
    QVector<MyRadio> m_results;

public:
    WorkerCheckRadio(
        const QVector<MyRadio> &source,
        int start,
        int end,
        QObject *parent = nullptr)
        : QThread(parent),
        m_source(source),
        m_start(start),
        m_end(end)
    {
    }

    QVector<MyRadio> results() const { return m_results; }

protected:
    void run() override {
        const int count = qMax(0, m_end - m_start);
        m_results.clear();
        m_results.reserve(count);

        for (int i = m_start; i < m_end; ++i) {
            MyRadio radio = m_source[i];
            radio.isLogoURLOk = checkURLImage(radio.url_logo.toStdString());
            radio.isStreamURLOk = checkURLStream(radio.url_stream.toStdString());

            qDebug() << "[Thread" << QThread::currentThreadId() << "]"
                     << radio.radioname
                     << "logo:" << radio.isLogoURLOk
                     << "stream:" << radio.isStreamURLOk;

            m_results.append(radio);
        }
    }

private:
    bool checkURLImage(const std::string &url)
    {
        QNetworkAccessManager manager;

        QNetworkRequest request(QUrl(QString::fromStdString(url)));

        QNetworkReply *reply = manager.head(request);

        QEventLoop loop;

        QObject::connect(reply, &QNetworkReply::finished,
                         &loop, &QEventLoop::quit);

        loop.exec();

        QString contentType = reply->header(
                                       QNetworkRequest::ContentTypeHeader
                                       ).toString();

        bool result = reply->error() == QNetworkReply::NoError
                      && contentType.startsWith("image/");

        reply->deleteLater();

        return result;
    }

    bool checkURLStream(const std::string &url)
    {
        /*
        const char *vlc_args[] = {
            "--no-video",
            "--aout=dummy",
            "--verbose=2"
        };
        libvlc_instance_t *inst = libvlc_new(3, vlc_args);
        if (!inst) {
            qCritical() << "Failed to initialize libVLC.";
            return false;
        }
        */
        const char *vlc_args[] = {
            "--no-video",
            "--aout=dummy",
            "--quiet",        // or "--verbose=0" (errors only), "--verbose=1" (warnings + errors)
            "--no-stats"
        };
        libvlc_instance_t *inst = libvlc_new(4, vlc_args);
        if (!inst) {
            qCritical() << "Failed to initialize libVLC.";
            return false;
        }

        libvlc_log_set(inst, onVlcLog, nullptr);

        libvlc_media_t *media = libvlc_media_new_location(inst, url.c_str());
        if (!media) {
            qCritical() << "Failed to create media.";
            libvlc_log_unset(inst);
            libvlc_release(inst);
            return false;
        }
        libvlc_media_add_option(media, ":network-caching=1500");

        libvlc_media_player_t *player = libvlc_media_player_new_from_media(media);
        libvlc_media_release(media);

        VlcCheckState state;
        libvlc_event_manager_t *em = libvlc_media_player_event_manager(player);
        libvlc_event_attach(em, libvlc_MediaPlayerPlaying, onVlcEvent, &state);
        libvlc_event_attach(em, libvlc_MediaPlayerEndReached, onVlcEvent, &state);
        libvlc_event_attach(em, libvlc_MediaPlayerEncounteredError, onVlcEvent, &state);

        qDebug() << "Connecting to:" << QString::fromStdString(url);
        if (libvlc_media_player_play(player) != 0) {
            qCritical() << "Failed to start playback.";
            libvlc_media_player_release(player);
            libvlc_log_unset(inst);
            libvlc_release(inst);
            return false;
        }

        // Wait up to 3000ms, exiting early on failure or confirmed playback
        constexpr int stepMs = 100;
        int elapsed = 0;
        while (elapsed < 3000) {
            if (state.failed.load(std::memory_order_acquire)) break;
            if (state.playing.load(std::memory_order_acquire) || state.ended.load(std::memory_order_acquire)) {
                break;
            }
            QThread::msleep(stepMs);
            elapsed += stepMs;
        }

        libvlc_media_player_stop(player);
        libvlc_media_player_release(player);
        libvlc_log_unset(inst);
        libvlc_release(inst);

        return (state.playing.load(std::memory_order_acquire) || state.ended.load(std::memory_order_acquire))
               && !state.failed.load(std::memory_order_acquire);
    }
};

#endif // MY_WORKER_H
