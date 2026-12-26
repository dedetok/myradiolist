
#include <QCoreApplication>
#include <QSocketNotifier>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QTemporaryFile>
#include <QEventLoop>
#include <QVector>
#include <QUrl>
#include <QDebug>

#include <csignal>
#include <sys/socket.h>
#include <unistd.h>

#include <string>
#include <exception>
#include <utility>

#include "csv.h"
#include "my_worker.h"

/*
 * $ cmake --build build/Desktop-Debug --verbose
 * $ ./build/Desktop-Debug/TestRadioIntenet
 */

// --------------------------------------------------
// Unix signal handling
// --------------------------------------------------

static int sigintFd[2] = {-1, -1};

// Async-signal-safe: wake up Qt event loop.
static void handleUnixSignal(int)
{
    const char byte = 1;
    ::write(sigintFd[1], &byte, sizeof(byte));
}

// --------------------------------------------------
// Radio list
// --------------------------------------------------

const QUrl csvUrl(
    QStringLiteral("https://raw.githubusercontent.com/dedetok/myradiolist/main/myradio_radiolist.csv")
    );

QVector<MyRadio> MyRadios;

// --------------------------------------------------
// Download and parse CSV
// --------------------------------------------------

bool loadRadioListFromGitHub(
    QNetworkAccessManager &nam,
    QVector<MyRadio> &outRadios)
{
    QNetworkRequest request(csvUrl);

    request.setAttribute(
        QNetworkRequest::RedirectPolicyAttribute,
        QNetworkRequest::NoLessSafeRedirectPolicy
        );

    QNetworkReply *reply = nam.get(request);

    QEventLoop loop;

    QObject::connect(
        reply,
        &QNetworkReply::finished,
        &loop,
        &QEventLoop::quit
        );

    loop.exec();

    if (reply->error() != QNetworkReply::NoError) {
        qWarning() << "CSV download failed:"
                   << reply->errorString();

        reply->deleteLater();
        return false;
    }

    QByteArray csvData = reply->readAll();
    reply->deleteLater();

    QTemporaryFile tempFile;

    if (!tempFile.open()) {
        qWarning() << "Failed to create temporary CSV file";
        return false;
    }

    tempFile.write(csvData);
    tempFile.flush();

    QVector<MyRadio> parsed;

    try {
        io::CSVReader<
            6,
            io::trim_chars<' ', '\t'>,
            io::double_quote_escape<';', '"'>
            > in(tempFile.fileName().toStdString());

        in.read_header(
            io::ignore_extra_column,
            "country",
            "city",
            "radioname",
            "url_logo",
            "url_stream",
            "website"
            );

        std::string country;
        std::string city;
        std::string radioname;
        std::string url_logo;
        std::string url_stream;
        std::string website;

        while (in.read_row(
            country,
            city,
            radioname,
            url_logo,
            url_stream,
            website))
        {
            MyRadio radio;

            radio.country = QString::fromStdString(country);
            radio.city = QString::fromStdString(city);
            radio.radioname = QString::fromStdString(radioname);
            radio.url_logo = QString::fromStdString(url_logo);
            radio.url_stream = QString::fromStdString(url_stream);
            radio.website = QString::fromStdString(website);

            radio.isLogoURLOk = true;
            radio.isStreamURLOk = true;

            parsed.append(radio);
        }

    } catch (const std::exception &ex) {
        qWarning() << "CSV parse error:" << ex.what();
        return false;
    }

    outRadios = std::move(parsed);

    return true;
}

// ---------------- writing csv
inline QString escapeCsvField(const QString &value)
{
    QString escaped = value;
    escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

QString radioListToCsvString(const QVector<MyRadio> &radios, bool includeHeader = true)
{
    QString out;
    out.reserve(radios.size() * 160);

    if (includeHeader) {
        out += QStringLiteral(
            "\"country\";\"city\";\"radioname\";\"url_logo\";\"url_stream\";\"website\";\"isLogoURLOk\";\"isStreamURLOk\"\n"
            );
    }

    for (const MyRadio &r : radios) {
        out += escapeCsvField(r.country)    + QLatin1Char(';')
        + escapeCsvField(r.city)       + QLatin1Char(';')
            + escapeCsvField(r.radioname)  + QLatin1Char(';')
            + escapeCsvField(r.url_logo)   + QLatin1Char(';')
            + escapeCsvField(r.url_stream) + QLatin1Char(';')
            + escapeCsvField(r.website)    + QLatin1Char(';')
            + escapeCsvField(r.isLogoURLOk ? QStringLiteral("true") : QStringLiteral("false")) + QLatin1Char(';')
            + escapeCsvField(r.isStreamURLOk ? QStringLiteral("true") : QStringLiteral("false"))
            + QLatin1Char('\n');
    }

    return out;
}


// --------------------------------------------------
// Main application
// --------------------------------------------------

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);

    // Download radio list
    QNetworkAccessManager nam;

    if (!loadRadioListFromGitHub(nam, MyRadios)) {
        qWarning() << "Could not populate MyRadios";
        return 1;
    }

    qInfo() << "Loaded" << MyRadios.size() << "radios";

    if (!MyRadios.isEmpty()) {
        qInfo() << "First:"
                << MyRadios.first().radioname
                << MyRadios.first().url_stream;
    }

    // --------------------------------------------------
    // Setup Ctrl+C / SIGTERM handling
    // --------------------------------------------------

    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, sigintFd) != 0) {
        qCritical() << "Failed to create signal socket pair";
        return 1;
    }

    QSocketNotifier snInt(sigintFd[0], QSocketNotifier::Read);

    QObject::connect(
        &snInt,
        &QSocketNotifier::activated,
        &app,
        [&]() {
            snInt.setEnabled(false);

            char buffer[32];
            ::read(sigintFd[0], buffer, sizeof(buffer));

            qInfo() << "Stopping application...";
            app.quit();
        }
        );

    struct sigaction sigAction {};

    sigAction.sa_handler = handleUnixSignal;
    sigemptyset(&sigAction.sa_mask);
    sigAction.sa_flags = SA_RESTART;

    if (::sigaction(SIGINT, &sigAction, nullptr) != 0 ||
        ::sigaction(SIGTERM, &sigAction, nullptr) != 0) {

        qCritical() << "Failed to register signal handlers";

        ::close(sigintFd[0]);
        ::close(sigintFd[1]);

        return 1;
    }

    // --------------------------------------------------
    // Test first radio
    // --------------------------------------------------

    constexpr int numThreads = 4;
    const int total = MyRadios.size();
    const int chunkSize = (total + numThreads - 1) / numThreads;

    QVector<WorkerCheckRadio*> workers;
    workers.reserve(numThreads);

    for (int t = 0; t < numThreads; ++t) {
        const int start = t * chunkSize;
        const int end = qMin(start + chunkSize, total);
        if (start >= end) break;

        auto *worker = new WorkerCheckRadio(MyRadios, start, end);
        workers.append(worker);
        worker->start();
    }

    QVector<MyRadio> mergedRadios;
    mergedRadios.reserve(total);

    for (WorkerCheckRadio *worker : workers) {
        worker->wait();
        mergedRadios.append(worker->results());
        delete worker;
    }

    MyRadios = std::move(mergedRadios);
    qInfo() << "Merged" << MyRadios.size() << "checked radios";

    const QString outputCsv = radioListToCsvString(MyRadios);

    QFile outFile(QStringLiteral("output.csv"));
    if (outFile.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        QTextStream ts(&outFile);
        ts.setEncoding(QStringConverter::Utf8);
        ts << outputCsv;
        outFile.flush();
        qInfo() << "Wrote" << outFile.fileName() << "(" << outputCsv.size() << "chars )";
    } else {
        qWarning() << "Failed to write output.csv:" << outFile.errorString();
    }

    // Exit immediately after writing instead of hanging in app.exec()
    ::close(sigintFd[0]);
    ::close(sigintFd[1]);

    return 0;
}
