#include "include/ui/mainwindow.h"

#include "include/stats/traffic/TrafficLooper.hpp"
#include "include/api/RPC.h"
#include "include/ui/utils//MessageBoxTimer.h"
#include "3rdparty/qv2ray/v2/proxy/QvProxyConfigurator.hpp"

#include <QInputDialog>
#include <QPushButton>
#include <QDesktopServices>
#include <QMessageBox>
#include <QJsonDocument>

#include "include/configs/generate.h"
#include "include/database/GroupsRepo.h"
#include "include/database/ProfilesRepo.h"

#include "include/sys/Process.hpp"

#include <algorithm>
#include <cmath>

#include <memory>

// rpc

using namespace API;

namespace {
    // Traffic watchdog probes: a bulk download must complete with at least minBytes.
    // A block that cuts the connection after ~16 KB lets tiny replies through but stalls these.
    struct TrafficProbeTarget {
        const char *url;
        qint64 minBytes;
    };
    constexpr TrafficProbeTarget kTrafficProbeTargets[] = {
        {"https://speed.cloudflare.com/__down?bytes=131072", 131072},
        {"https://www.google.com/", 32768}, // page size is not fixed, hence the lower bar
    };
    constexpr int kTrafficProbeTimeoutMs = 8000;

    // While a group speed test runs the core's single SpeedTest progress slot belongs to it, so the
    // watchdog falls back to a light URL test (RPC Test) that does not touch that slot.
    constexpr const char *kTrafficLightProbeUrls[] = {
        "http://www.google.com/generate_204",
        "https://www.youtube.com/generate_204",
        "http://cp.cloudflare.com/",
    };
    constexpr int kTrafficLightProbeTimeoutMs = 4000;

    struct TrafficProbeOutcome {
        bool ok = false;
        int latency = 0;
        QString error;
    };

    // Simple-download probe: the download must complete with at least minBytes.
    TrafficProbeOutcome probeTrafficByDownload(const char *url, qint64 minBytes) {
        libcore::SpeedTestRequest req;
        req.test_current = true;
        req.use_default_outbound = true;
        req.simple_download = true;
        req.test_download = false;
        req.test_upload = false;
        req.only_country = false;
        req.simple_download_addr = url;
        req.timeout_ms = kTrafficProbeTimeoutMs;

        bool rpcOK = false;
        auto result = defaultClient->SpeedTest(&rpcOK, req);
        if (!rpcOK || result.results.empty()) return {false, 0, "RPC test failed"};
        const auto &res = result.results[0];
        if (!res.error.value().empty()) return {false, 0, QString::fromStdString(res.error.value())};
        if (res.cancelled.value()) return {false, 0, "Traffic check cancelled"};
        if (res.dl_bytes.value() < minBytes) {
            // A block that cuts the connection after a few KB passes headers but stalls the body.
            return {false, 0, QString("Transfer from %1 stalled at %2 of %3 bytes")
                .arg(QString::fromLatin1(url)).arg(res.dl_bytes.value()).arg(minBytes)};
        }
        return {true, res.latency.value(), {}};
    }

    // Light probe for the time a group speed test owns the core's SpeedTest slot.
    TrafficProbeOutcome probeTrafficByUrlTest(const char *url) {
        libcore::TestReq req;
        req.test_current = true;
        req.url = url;
        req.test_timeout_ms = kTrafficLightProbeTimeoutMs;

        bool rpcOK = false;
        auto result = defaultClient->Test(&rpcOK, req);
        if (!rpcOK || result.results.empty()) return {false, 0, "RPC test failed"};
        const auto &res = result.results[0];
        const int latency = res.latency_ms.value();
        if (res.error.value().empty() && latency > 0) return {true, latency, {}};
        return {false, 0, QString::fromStdString(res.error.value())};
    }
}

void MainWindow::setup_rpc(QLocalSocket *socket) {
    // The Client is long-lived and never recreated; on core restart we only
    // swap the underlying connection so worker threads holding `defaultClient`
    // never touch freed memory.
    QMutexLocker lock(&defaultClientMutex);
    if (defaultClient == nullptr) {
        defaultClient = new Client();
    }
    defaultClient->Reconnect(socket);

    // Loopers run for the lifetime of the app, start only once
    if (!rpc_started) {
        rpc_started = true;
        runOnNewThread([=] { Stats::trafficLooper->Loop(); });
        runOnNewThread([=] { Stats::connection_lister->Loop(); });
    }
}

void MainWindow::runURLTest(const QString& config, const QString& xrayConfig, bool useDefault, const QStringList& outboundTags, const QMap<QString, int>& tag2entID, int entID) {
    if (stopSpeedtest.load()) {
        MW_show_log(tr("Profile test aborted"));
        return;
    }

    libcore::TestReq req;
    for (const auto &item: outboundTags) {
        req.outbound_tags.push_back(item.toStdString());
    }
    req.config = config.toStdString();
    req.url = Configs::dataManager->settingsRepo->test_latency_url.toStdString();
    req.use_default_outbound = useDefault;
    req.max_concurrency = Configs::dataManager->settingsRepo->test_concurrent;
    req.test_timeout_ms = Configs::dataManager->settingsRepo->url_test_timeout_ms;
    req.xray_config = xrayConfig.toStdString();
    req.need_xray = !xrayConfig.isEmpty();

    auto done = new QMutex;
    done->lock();
    runOnNewThread([=,this]
    {
        bool ok;
        while (true)
        {
            QThread::msleep(200);
            if (done->try_lock()) break;
            auto resp = defaultClient->QueryURLTest(&ok);
            if (!ok || resp.results.empty())
            {
                continue;
            }

            bool needRefresh = false;
            QList<int> profileIDs;
            for (const auto& res : resp.results)
            {
                dataViewHtmlGenerator_.addTestProgress();
                UpdateDataView();
                int entid = -1;
                if (!tag2entID.empty()) {
                    entid = tag2entID.count(QString::fromStdString(res.outbound_tag.value())) == 0 ? -1 : tag2entID[QString::fromStdString(res.outbound_tag.value())];
                }
                if (entid == -1) {
                    continue;
                }
                profileIDs << entid;
                auto ent = Configs::dataManager->profilesRepo->GetProfile(entid);
                if (ent == nullptr) {
                    continue;
                }
                if (res.error.value().empty()) {
                    ent->latency = res.latency_ms.value();
                    ent->is_broken = false;
                } else {
                    if (QString::fromStdString(res.error.value()).contains("test aborted") ||
                        QString::fromStdString(res.error.value()).contains("context canceled")) ent->latency=0;
                    else {
                        ent->latency = -1;
                        MW_show_log(tr("[%1] test error: %2").arg(ent->outbound->DisplayTypeAndName(), QString::fromStdString(res.error.value())));
                    }
                }
                Configs::dataManager->profilesRepo->Save(ent);
                refreshProfileAfterTest(ent->id);
                needRefresh = true;
            }
            if (needRefresh)
            {
                UpdateDataView(true);
                runOnUiThread([=,this]{
                    refresh_proxy_list(profileIDs);
                });
            }
        }
        done->unlock();
        delete done;
    });
    bool rpcOK;
    auto result = defaultClient->Test(&rpcOK, req);
    done->unlock();
    //
    if (!rpcOK || result.results.empty()) return;

    for (const auto &res: result.results) {
        if (!tag2entID.empty()) {
            entID = tag2entID.count(QString::fromStdString(res.outbound_tag.value())) == 0 ? -1 : tag2entID[QString::fromStdString(res.outbound_tag.value())];
        }
        if (entID == -1) {
            MW_show_log(tr("Something is very wrong, the subject ent cannot be found!"));
            continue;
        }

        auto ent = Configs::dataManager->profilesRepo->GetProfile(entID);
        if (ent == nullptr) {
            MW_show_log(tr("Profile manager data is corrupted, try again."));
            continue;
        }

        if (res.error.value().empty()) {
            ent->latency = res.latency_ms.value();
            ent->is_broken = false;
        } else {
            if (QString::fromStdString(res.error.value()).contains("test aborted") ||
                QString::fromStdString(res.error.value()).contains("context canceled")) ent->latency=0;
            else {
                ent->latency = -1;
                MW_show_log(tr("[%1] test error: %2").arg(ent->outbound->DisplayTypeAndName(), QString::fromStdString(res.error.value())));
            }
        }
        Configs::dataManager->profilesRepo->Save(ent);
        refreshProfileAfterTest(ent->id);
    }
}

void MainWindow::runIPTest(const QString& config, const QString& xrayConfig, bool useDefault, const QStringList& outboundTags, const QMap<QString, int>& tag2entID, int entID) {
    if (stopSpeedtest.load()) {
        MW_show_log(tr("Profile test aborted"));
        return;
    }

    libcore::IPTestRequest req;
    for (const auto &item: outboundTags) {
        req.outbound_tags.push_back(item.toStdString());
    }
    req.config = config.toStdString();
    req.use_default_outbound = useDefault;
    req.max_concurrency = Configs::dataManager->settingsRepo->test_concurrent;
    req.test_timeout_ms = Configs::dataManager->settingsRepo->url_test_timeout_ms;
    req.xray_config = xrayConfig.toStdString();
    req.need_xray = !xrayConfig.isEmpty();

    auto done = new QMutex;
    done->lock();
    runOnNewThread([=,this]
    {
        bool ok;
        while (true)
        {
            QThread::msleep(200);
            if (done->try_lock()) break;
            auto resp = defaultClient->QueryIPTest(&ok);
            if (!ok || resp.results.empty())
            {
                continue;
            }

            bool needRefresh = false;
            QList<int> profileIDs;
            for (const auto& res : resp.results)
            {
                dataViewHtmlGenerator_.addTestProgress();
                UpdateDataView();
                int entid = -1;
                if (!tag2entID.empty()) {
                    entid = tag2entID.count(QString::fromStdString(res.outbound_tag.value())) == 0 ? -1 : tag2entID[QString::fromStdString(res.outbound_tag.value())];
                }
                if (entid == -1) {
                    continue;
                }
                profileIDs << entid;
                auto ent = Configs::dataManager->profilesRepo->GetProfile(entid);
                if (ent == nullptr) {
                    continue;
                }
                if (res.error.value().empty()) {
                    ent->ip_out = QString::fromStdString(res.ip.value());
                    ent->test_country = QString::fromStdString(res.country_code.value());
                } else {
                    if (!QString::fromStdString(res.error.value()).contains("test aborted") &&
                        !QString::fromStdString(res.error.value()).contains("context canceled")) {
                        MW_show_log(tr("[%1] IP test error: %2").arg(ent->outbound->DisplayTypeAndName(), QString::fromStdString(res.error.value())));
                    }
                    ent->ip_out.clear();
                    ent->test_country.clear();
                }
                Configs::dataManager->profilesRepo->Save(ent);
                refreshProfileAfterTest(ent->id);
                needRefresh = true;
            }
            if (needRefresh)
            {
                UpdateDataView(true);
                runOnUiThread([=,this]{
                    refresh_proxy_list(profileIDs);
                });
            }
        }
        done->unlock();
        delete done;
    });
    bool rpcOK;
    auto result = defaultClient->IPTest(&rpcOK, req);
    done->unlock();
    //
    if (!rpcOK || result.results.empty()) return;

    for (const auto &res: result.results) {
        if (!tag2entID.empty()) {
            entID = tag2entID.count(QString::fromStdString(res.outbound_tag.value())) == 0 ? -1 : tag2entID[QString::fromStdString(res.outbound_tag.value())];
        }
        if (entID == -1) {
            MW_show_log(tr("Something is very wrong, the subject ent cannot be found!"));
            continue;
        }

        auto ent = Configs::dataManager->profilesRepo->GetProfile(entID);
        if (ent == nullptr) {
            MW_show_log(tr("Profile manager data is corrupted, try again."));
            continue;
        }

        if (res.error.value().empty()) {
            ent->ip_out = QString::fromStdString(res.ip.value());
            ent->test_country = QString::fromStdString(res.country_code.value());
        } else {
            if (!QString::fromStdString(res.error.value()).contains("test aborted") &&
                !QString::fromStdString(res.error.value()).contains("context canceled")) {
                MW_show_log(tr("[%1] IP test error: %2").arg(ent->outbound->DisplayTypeAndName(), QString::fromStdString(res.error.value())));
            }
            ent->ip_out.clear();
            ent->test_country.clear();
        }
        Configs::dataManager->profilesRepo->Save(ent);
        refreshProfileAfterTest(ent->id);
    }
}

void MainWindow::urltest_current_group(const QList<int>& profileIDs) {
    if (profileIDs.isEmpty()) {
        return;
    }
    if (!speedtestRunning.tryLock()) {
        MessageBoxWarning(software_name, tr("The last url test did not exit completely, please wait. If it persists, please restart the program."));
        return;
    }

    runOnNewThread([this, profileIDs]() {
        stopSpeedtest.store(false);
        dataViewHtmlGenerator_.seedLatencyTest(DataViewHtmlGenerator::LatencyTestPanelState::Kind::Url, profileIDs.size());
        UpdateDataView(true);
        auto speedTestFunc = [=, this](const QList<std::shared_ptr<Configs::Profile>>& profileSlice, const QList<int>& ids) {
            auto buildObject = Configs::BuildTestConfig(profileSlice);
            if (!buildObject->error.isEmpty()) {
                MW_show_log(tr("Failed to build test config for batch: ") + buildObject->error);
                return;
            }

            std::atomic<int> counter(0);
            auto testCount = buildObject->fullConfigs.size() + (!buildObject->outboundTags.empty());
            for (const auto &entID: buildObject->fullConfigs.keys()) {
                auto configStr = buildObject->fullConfigs[entID];
                auto func = [this, &counter, testCount, configStr, entID]() {
                    runURLTest(configStr, "", true, {}, {}, entID);
                    ++counter;
                    if (counter.load() == testCount) {
                        speedtestRunning.unlock();
                    }
                };
                parallelCoreCallPool->start(func);
            }

            if (!buildObject->outboundTags.empty()) {
                auto func = [this, &buildObject, &counter, testCount]() {
                    auto xrayConf = buildObject->isXrayNeeded ? QJsonObject2QString(buildObject->xrayConfig, false) : "";
                    runURLTest(QJsonObject2QString(buildObject->coreConfig, false),xrayConf, false, buildObject->outboundTags, buildObject->tag2entID);
                    ++counter;
                    if (counter.load() == testCount) {
                        speedtestRunning.unlock();
                    }
                };
                parallelCoreCallPool->start(func);
            }
            if (testCount == 0) speedtestRunning.unlock();

            speedtestRunning.lock();
            MW_show_log("URL test for batch done.");
            runOnUiThread([=,this]{
                refresh_proxy_list(ids);
            });
        };
        std::shared_ptr<Configs::Group> currentGroup;
        for (int i=0;i<profileIDs.length();i+=100) {
            if (stopSpeedtest.load()) break;
            auto profileIDsSlice = profileIDs.mid(i, 100);
            auto profiles = Configs::dataManager->profilesRepo->GetProfileBatch(profileIDsSlice);
            if (!currentGroup && !profiles.isEmpty()) {
                currentGroup = Configs::dataManager->groupsRepo->GetGroup(profiles[0]->gid);
            }
            speedTestFunc(profiles, profileIDsSlice);
        }
        dataViewHtmlGenerator_.clearTestSections();
        UpdateDataView(true);
        speedtestRunning.unlock();
        if (currentGroup->auto_clear_unavailable) {
            MW_show_log("URL test finished, clearing unavailable profiles...");
            runOnUiThread([=, this] {
               clearUnavailableProfiles(false, profileIDs);
            });
        }
        MW_show_log(tr("URL test finished!"));
    });
}

void MainWindow::stopTests() {
    stopSpeedtest.store(true);
    bool ok;
    defaultClient->StopTests(&ok);

    if (!ok) {
        MW_show_log(tr("Failed to stop tests"));
    }
}

void MainWindow::url_test_current() {
    last_test_time = QDateTime::currentSecsSinceEpoch();
    ui->label_running->setText(tr("Testing"));

    runOnNewThread([=,this] {
        libcore::TestReq req;
        req.test_current = true;
        req.url = Configs::dataManager->settingsRepo->test_latency_url.toStdString();

        bool rpcOK;
        auto result = defaultClient->Test(&rpcOK, req);
        if (!rpcOK || result.results.empty()) return;

        auto latency = result.results[0].latency_ms.value();
        last_test_time = QDateTime::currentSecsSinceEpoch();

        runOnUiThread([=,this] {
            if (!result.results[0].error.value().empty()) {
                MW_show_log(QString("UrlTest error: %1").arg(QString::fromStdString(result.results[0].error.value())));
            }
            if (latency <= 0) {
                ui->label_running->setText(tr("Test Result") + ": " + tr("Unavailable"));
            } else if (latency > 0) {
                ui->label_running->setText(tr("Test Result") + ": " + QString("%1 ms").arg(latency));
            }
        });
    });
}

void MainWindow::iptest_current_group(const QList<int>& profileIDs) {
    if (profileIDs.isEmpty()) {
        return;
    }
    if (!speedtestRunning.tryLock()) {
        MessageBoxWarning(software_name, tr("The last test did not exit completely, please wait. If it persists, please restart the program."));
        return;
    }

    runOnNewThread([this, profileIDs]() {
        stopSpeedtest.store(false);
        dataViewHtmlGenerator_.seedLatencyTest(DataViewHtmlGenerator::LatencyTestPanelState::Kind::Ip, profileIDs.size());
        UpdateDataView(true);
        auto ipTestFunc = [=, this](const QList<std::shared_ptr<Configs::Profile>>& profileSlice, const QList<int>& ids) {
            auto buildObject = Configs::BuildTestConfig(profileSlice);
            if (!buildObject->error.isEmpty()) {
                MW_show_log(tr("Failed to build test config for batch: ") + buildObject->error);
                return;
            }

            std::atomic<int> counter(0);
            auto testCount = buildObject->fullConfigs.size() + (!buildObject->outboundTags.empty());
            for (const auto &entID: buildObject->fullConfigs.keys()) {
                auto configStr = buildObject->fullConfigs[entID];
                auto func = [this, &counter, testCount, configStr, entID]() {
                    runIPTest(configStr, "", true, {}, {}, entID);
                    ++counter;
                    if (counter.load() == testCount) {
                        speedtestRunning.unlock();
                    }
                };
                parallelCoreCallPool->start(func);
            }

            if (!buildObject->outboundTags.empty()) {
                auto func = [this, &buildObject, &counter, testCount]() {
                    auto xrayConf = buildObject->isXrayNeeded ? QJsonObject2QString(buildObject->xrayConfig, false) : "";
                    runIPTest(QJsonObject2QString(buildObject->coreConfig, false), xrayConf, false, buildObject->outboundTags, buildObject->tag2entID);
                    ++counter;
                    if (counter.load() == testCount) {
                        speedtestRunning.unlock();
                    }
                };
                parallelCoreCallPool->start(func);
            }
            if (testCount == 0) speedtestRunning.unlock();

            speedtestRunning.lock();
            MW_show_log("IP test for batch done.");
            runOnUiThread([=,this]{
                refresh_proxy_list(ids);
            });
        };
        for (int i = 0; i < profileIDs.length(); i += 100) {
            if (stopSpeedtest.load()) break;
            auto profileIDsSlice = profileIDs.mid(i, 100);
            auto profiles = Configs::dataManager->profilesRepo->GetProfileBatch(profileIDsSlice);
            ipTestFunc(profiles, profileIDsSlice);
        }
        dataViewHtmlGenerator_.clearTestSections();
        UpdateDataView(true);
        speedtestRunning.unlock();
        MW_show_log(tr("IP test finished!"));
    });
}

void MainWindow::speedtest_current_group(const QList<int>& profileIDs, bool testCurrent,
                                         std::function<void()> onFinished, bool silentIfBusy)
{
    if (profileIDs.isEmpty() && !testCurrent) {
        return;
    }
    if (!speedtestRunning.tryLock()) {
        // A periodic call must not pop up a warning; it can retry on the next timer tick.
        if (!silentIfBusy) {
            MessageBoxWarning(software_name, tr("The last test did not finish completely, please wait. If it persists, please restart the program."));
        } else {
            MW_show_log(tr("Speedtest skipped: another test is already running."));
        }
        return;
    }

    currentUnderTest.store(testCurrent);
    groupSpeedtestActive.store(true);

    runOnNewThread([this, profileIDs, testCurrent, onFinished]() {
        stopSpeedtest.store(false);
        // The watchdog's download probe (bounded by kTrafficProbeTimeoutMs) may still hold the core's
        // SpeedTest slot; later probes are light because groupSpeedtestActive is already set.
        for (int waitedMs = 0; trafficDownloadProbeActive.load() && waitedMs < 2 * kTrafficProbeTimeoutMs; waitedMs += 100) {
            QThread::msleep(100);
        }
        if (!testCurrent)
        {
            dataViewHtmlGenerator_.seedSpeedTest(profileIDs.size());
            UpdateDataView(true);
            auto speedTestFunc = [=, this](const QList<std::shared_ptr<Configs::Profile>>& profileSlice) {
                auto buildObject = Configs::BuildTestConfig(profileSlice);
                if (!buildObject->error.isEmpty()) {
                    MW_show_log(tr("Failed to build batch test config: ") + buildObject->error);
                    return;
                }

                for (const auto &entID: buildObject->fullConfigs.keys()) {
                    auto configStr = buildObject->fullConfigs[entID];
                    runSpeedTest(configStr, "", true, false, {}, {}, entID);
                }

                if (!buildObject->outboundTags.empty()) {
                    auto xrayConf = buildObject->isXrayNeeded ? QJsonObject2QString(buildObject->xrayConfig, true) : "";
                    runSpeedTest(QJsonObject2QString(buildObject->coreConfig, false), xrayConf, false, false, buildObject->outboundTags, buildObject->tag2entID, -1);
                }
            };
            int stepSize = Configs::dataManager->settingsRepo->speed_test_mode == Configs::TestConfig::COUNTRY ? 100 : 1;
            for (int i=0;i<profileIDs.length();i+=stepSize) {
                if (stopSpeedtest.load()) break;
                auto profileIDsSlice = profileIDs.mid(i, stepSize);
                auto profiles = Configs::dataManager->profilesRepo->GetProfileBatch(profileIDsSlice);
                speedTestFunc(profiles);
            }
        } else
        {
            dataViewHtmlGenerator_.seedSpeedTest(1);
            runSpeedTest("", "", true, true, {}, {}, -1);
            currentUnderTest.store(false);
        }
        const bool completed = !stopSpeedtest.load();
        dataViewHtmlGenerator_.clearTestSections();
        UpdateDataView(true);
        groupSpeedtestActive.store(false);
        speedtestRunning.unlock();
        runOnUiThread([=,this]{
            refresh_proxy_list(profileIDs);
            MW_show_log(tr("Speedtest finished!"));
            if (onFinished && completed) onFinished();
        });
    });
}

void MainWindow::querySpeedtest(const QMap<QString, int>& tag2entID, bool testCurrent, int entID)
{
    bool ok;
    auto res = defaultClient->QueryCurrentSpeedTests(&ok);
    if (!ok || !res.is_running.value())
    {
        return;
    }
    if (!testCurrent && !tag2entID.empty()) {
        // A result of some other test (e.g. the traffic watchdog probe) is not ours: skip it silently.
        const auto tagIt = tag2entID.constFind(QString::fromStdString(res.result.value().outbound_tag.value()));
        if (tagIt == tag2entID.constEnd()) return;
        entID = tagIt.value();
    }
    auto profile = testCurrent ? running : Configs::dataManager->profilesRepo->GetProfile(entID);
    if (profile == nullptr)
    {
        return;
    }
    runOnUiThread([=, this]
    {
        dataViewHtmlGenerator_.setSpeedtestProgress(profile->outbound->name, res.result.value());
        UpdateDataView();

        if (res.result.value().error.value().empty() && !res.result.value().cancelled.value())
        {
            if (!res.result.value().dl_speed.value().empty()) profile->dl_speed = Configs::measuredSpeedOrNA(QString::fromStdString(res.result.value().dl_speed.value()));
            if (!res.result.value().ul_speed.value().empty()) profile->ul_speed = Configs::measuredSpeedOrNA(QString::fromStdString(res.result.value().ul_speed.value()));
            if (profile->latency <= 0 && res.result.value().latency.value() > 0) profile->latency = res.result.value().latency.value();
            if (!res.result->server_country.value().empty()) profile->test_country = CountryNameToCode(QString::fromStdString(res.result.value().server_country.value()));
            refresh_proxy_list({profile->id});
        }
    });
}

void MainWindow::queryCountryTest(const QMap<QString, int>& tag2entID, bool testCurrent, int entID)
{
    bool ok;
    auto res = defaultClient->QueryCountryTestResults(&ok);
    if (!ok || res.results.empty())
    {
        return;
    }
    for (const auto& result : res.results)
    {
        dataViewHtmlGenerator_.addTestProgress();
        UpdateDataView();
        if (!testCurrent && !tag2entID.empty()) {
            entID = tag2entID.count(QString::fromStdString(result.outbound_tag.value())) == 0 ? -1 : tag2entID[QString::fromStdString(result.outbound_tag.value())];
        }
        auto profile = testCurrent ? running : Configs::dataManager->profilesRepo->GetProfile(entID);
        if (profile == nullptr)
        {
            return;
        }
        runOnUiThread([=, this]
        {
            if (result.error.value().empty() && !result.cancelled.value())
            {
                if (profile->latency <= 0 && result.latency.value() > 0) profile->latency = result.latency.value();
                if (!result.server_country.value().empty()) profile->test_country = CountryNameToCode(QString::fromStdString(result.server_country.value()));
                refresh_proxy_list({profile->id});
            }
        });
    }
    UpdateDataView(true);
}


void MainWindow::runSpeedTest(const QString& config, const QString& xrayConfig, bool useDefault, bool testCurrent, const QStringList& outboundTags, const QMap<QString, int>& tag2entID, int entID)
{
    if (stopSpeedtest.load()) {
        MW_show_log(tr("Profile speed test aborted"));
        return;
    }

    libcore::SpeedTestRequest req;
    auto speedtestConf = Configs::dataManager->settingsRepo->speed_test_mode;
    for (const auto &item: outboundTags) {
        req.outbound_tags.push_back(item.toStdString());
    }
    req.config = config.toStdString();
    req.use_default_outbound = useDefault;
    req.test_download = speedtestConf == Configs::TestConfig::FULL || speedtestConf == Configs::TestConfig::DL;
    req.test_upload = speedtestConf == Configs::TestConfig::FULL || speedtestConf == Configs::TestConfig::UL;
    req.simple_download = speedtestConf == Configs::TestConfig::SIMPLEDL;
    req.simple_download_addr = Configs::dataManager->settingsRepo->simple_dl_url.toStdString();
    req.test_current = testCurrent;
    req.timeout_ms = Configs::dataManager->settingsRepo->speed_test_timeout_ms;
    req.only_country = speedtestConf == Configs::TestConfig::COUNTRY;
    req.country_concurrency = Configs::dataManager->settingsRepo->test_concurrent;
    req.xray_config = xrayConfig.toStdString();
    req.need_xray = !xrayConfig.isEmpty();

    if (speedtestConf != Configs::TestConfig::COUNTRY) {
        dataViewHtmlGenerator_.addTestProgress();
        UpdateDataView();
    }

    // loop query result
    auto doneMu = new QMutex;
    doneMu->lock();
    runOnNewThread([=,this]
    {
        while (true) {
            QThread::msleep(100);
            if (doneMu->tryLock())
            {
                break;
            }
            if (speedtestConf == Configs::TestConfig::COUNTRY)
            {
                queryCountryTest(tag2entID, testCurrent, entID);
            } else
            {
                querySpeedtest(tag2entID, testCurrent, entID);
            }
        }
        doneMu->unlock();
        delete doneMu;
    });
    bool rpcOK;
    auto result = defaultClient->SpeedTest(&rpcOK, req);
    doneMu->unlock();
    //
    // Name of the tested server for the journal; a batch has no single one.
    const auto testedName = [&]() -> QString {
        const auto tested = testCurrent ? running : (entID != -1 ? Configs::dataManager->profilesRepo->GetProfile(entID) : nullptr);
        return tested ? tested->outbound->DisplayTypeAndName() : tr("batch of %1 servers").arg(outboundTags.size());
    };
    if (!rpcOK) {
        // The reason (timeout / core not running / connection lost / core error text) is in the lines the RPC client just logged.
        MW_show_log(tr("[%1] speed test failed, result lost (reason in the IPC lines above)").arg(testedName()));
        return;
    }
    if (result.results.empty()) {
        MW_show_log(tr("[%1] speed test: core returned no results").arg(testedName()));
        return;
    }

    for (const auto &res: result.results) {
        if (testCurrent) entID = running ? running->id : -1;
        else if (!tag2entID.empty()) {
            entID = tag2entID.count(QString::fromStdString(res.outbound_tag.value())) == 0 ? -1 : tag2entID[QString::fromStdString(res.outbound_tag.value())];
        }
        if (entID == -1) {
            MW_show_log(tr("Something is very wrong, the subject ent cannot be found!"));
            continue;
        }

        auto ent = Configs::dataManager->profilesRepo->GetProfile(entID);
        if (ent == nullptr) {
            MW_show_log(tr("Profile manager data is corrupted, try again."));
            continue;
        }

        if (res.cancelled.value()) {
            MW_show_log(tr("[%1] speed test cancelled").arg(ent->outbound->DisplayTypeAndName()));
            continue;
        }

        if (res.error.value().empty()) {
            ent->dl_speed = Configs::measuredSpeedOrNA(QString::fromStdString(res.dl_speed.value()));
            ent->ul_speed = Configs::measuredSpeedOrNA(QString::fromStdString(res.ul_speed.value()));
            // A successful test lifts a failed-latency mark too, so the server is a candidate again.
            if (ent->latency <= 0) ent->latency = std::max<int>(res.latency.value(), 0);
            ent->is_broken = false;
            if (!res.server_country.value().empty()) ent->test_country = CountryNameToCode(QString::fromStdString(res.server_country.value()));
        } else {
            ent->dl_speed = "N/A";
            ent->ul_speed = "N/A";
            ent->latency = -1;
            ent->test_country = "";
            MW_show_log(tr("[%1] speed test error: %2").arg(ent->outbound->DisplayTypeAndName(), QString::fromStdString(res.error.value())));
        }
        Configs::dataManager->profilesRepo->Save(ent);
        refreshProfileAfterTest(ent->id);
    }
}

bool MainWindow::set_system_dns(bool set, bool save_set) {
    if (!Configs::dataManager->settingsRepo->enable_dns_server) {
        MW_show_log(tr("You need to enable hijack DNS server first"));
        return false;
    }
    if (!get_elevated_permissions(4)) {
        return false;
    }
    bool rpcOK;
    QString res;
    if (set) {
        res = defaultClient->SetSystemDNS(&rpcOK, false);
    } else {
        res = defaultClient->SetSystemDNS(&rpcOK, true);
    }
    if (!rpcOK) {
        MW_show_log(tr("Failed to set system dns: ") + res);
        return false;
    }
    if (save_set) Configs::dataManager->settingsRepo->system_dns_set = set;
    return true;
}

bool MainWindow::healthCheckCurrentProfile(const std::shared_ptr<Configs::Profile>& ent, QString& error, int& latency) {
    latency = 0;
    error.clear();
    if (ent == nullptr) {
        error = tr("Profile is empty");
        return false;
    }

    libcore::TestReq req;
    req.test_current = true;
    auto url = Configs::dataManager->settingsRepo->test_latency_url.trimmed();
    if (url.isEmpty()) {
        url = "http://cp.cloudflare.com/";
    }
    req.url = url.toStdString();
    req.test_timeout_ms = Configs::dataManager->settingsRepo->url_test_timeout_ms;

    bool rpcOK = false;
    auto result = defaultClient->Test(&rpcOK, req);
    if (!rpcOK) {
        error = tr("Core RPC call failed");
        return false;
    }
    if (result.results.empty()) {
        error = tr("No healthcheck result");
        return false;
    }

    const auto& res = result.results[0];
    latency = res.latency_ms.value();
    if (!res.error.value().empty()) {
        error = QString::fromStdString(res.error.value());
        return false;
    }
    return true;
}

long double MainWindow::profileSpeedProduct(const std::shared_ptr<Configs::Profile>& ent) const {
    if (ent == nullptr || ent->latency < 0) return 0;
    const long double dl = static_cast<long double>(Configs::bitrateToBps(ent->dl_speed));
    const long double ul = static_cast<long double>(Configs::bitrateToBps(ent->ul_speed));
    if (!std::isfinite(dl) || !std::isfinite(ul) || dl <= 0 || ul <= 0) return 0;
    return dl * ul;
}

std::shared_ptr<Configs::Profile> MainWindow::selectAutoSwitchCandidate(const std::shared_ptr<Configs::Group>& group, const QSet<int>& triedIds) const {
    if (group == nullptr) return nullptr;

    const auto groupProfileIds = group->AutoSwitchProfiles();
    struct RankedProfile {
        std::shared_ptr<Configs::Profile> profile;
        int tier;
        long double speedProduct;
        int latency;
        int groupIndex;
    };

    QList<RankedProfile> candidates;
    for (int groupIndex = 0; groupIndex < groupProfileIds.size(); ++groupIndex) {
        const int id = groupProfileIds[groupIndex];
        if (triedIds.contains(id)) continue;
        auto profile = Configs::dataManager->profilesRepo->GetProfile(id);
        if (profile == nullptr || profile->outbound == nullptr || profile->outbound->invalid) continue;
        if (profile->type == "direct") continue;
        if (profile->is_broken) continue;
        // A failed latency test (latency < 0) is never a candidate.
        if (profile->latency < 0) continue;
        const long double speedProduct = profileSpeedProduct(profile);
        int tier;
        if (speedProduct > 0) tier = 1;
        else if (profile->latency > 0) tier = 2;
        else tier = 3;
        candidates.append({profile, tier, speedProduct, profile->latency, groupIndex});
    }
    if (candidates.isEmpty()) return nullptr;

    // Tier 1: measured speed, by download*upload descending. Tier 2: no speed but a
    // successful latency test, by latency ascending. Tier 3: not tested yet, in group order.
    // Ties inside a tier fall back to the group index, then the profile id.
    std::sort(candidates.begin(), candidates.end(),
              [](const RankedProfile& a, const RankedProfile& b) {
                  if (a.tier != b.tier) {
                      return a.tier < b.tier;
                  }
                  if (a.tier == 1 && a.speedProduct != b.speedProduct) {
                      return a.speedProduct > b.speedProduct;
                  }
                  if (a.tier == 2 && a.latency != b.latency) {
                      return a.latency < b.latency;
                  }
                  if (a.groupIndex != b.groupIndex) {
                      return a.groupIndex < b.groupIndex;
                  }
                  return a.profile->id < b.profile->id;
              });

    return candidates.first().profile;
}

void MainWindow::autoSpeedTestAndSwitch() {
    if (Configs::dataManager->settingsRepo->prepare_exit) return;

    // Prefer the running profile's group; fall back to the visible group so the periodic
    // test still refreshes data when nothing is connected.
    std::shared_ptr<Configs::Group> group;
    if (running != nullptr) group = Configs::dataManager->groupsRepo->GetGroup(running->gid);
    if (group == nullptr) group = Configs::dataManager->groupsRepo->CurrentGroup();
    if (group == nullptr || group->archive) return;

    // Periodic auto tests only need profiles that can actually participate in
    // auto-switching. Broken ones are included so a successful test can recover them.
    // Manual group tests still use the full profile list.
    const auto profileIDs = group->AutoSwitchProfiles();
    if (profileIDs.isEmpty()) return;

    MW_show_log(tr("Auto speed test started for group: %1").arg(group->name));
    speedtest_current_group(profileIDs, false, [this] { autoSwitchBySpeed(); }, true);
}

void MainWindow::autoSwitchBySpeed() {
    if (!Configs::dataManager->settingsRepo->auto_switch_enabled) return;
    if (running == nullptr) return;

    auto group = Configs::dataManager->groupsRepo->GetGroup(running->gid);
    if (group == nullptr) return;

    // The initial switch and every retry use exactly the same ranking function.
    auto best = selectAutoSwitchCandidate(group, QSet<int>{});
    if (best == nullptr || best->id == running->id) return;

    const long double currentSpeedProduct = profileSpeedProduct(running);
    const long double bestSpeedProduct = profileSpeedProduct(best);
    if (bestSpeedProduct <= 0) return;

    int threshold = Configs::dataManager->settingsRepo->auto_switch_speed_threshold;
    if (threshold < 0) threshold = 0;

    bool shouldSwitch;
    if (currentSpeedProduct <= 0) {
        // No usable measurement for the running server: any faster peer wins.
        shouldSwitch = true;
    } else {
        shouldSwitch = bestSpeedProduct * 100.0L >= currentSpeedProduct * (100.0L + threshold);
    }
    if (!shouldSwitch) return;

    const int bestId = best->id;
    MW_show_log(tr("Auto-switch by speed product: switching to %1 (better than the current server by at least %2%)")
        .arg(best->outbound ? best->outbound->DisplayTypeAndName() : best->name)
        .arg(threshold));
    runOnUiThread([=, this] { profile_start(bestId); });
}

void MainWindow::profile_start(int _id) {
    if (Configs::dataManager->settingsRepo->prepare_exit) return;
#ifdef Q_OS_LINUX
    if (Configs::dataManager->settingsRepo->enable_dns_server && Configs::dataManager->settingsRepo->dns_server_listen_port <= 1024) {
        if (!get_elevated_permissions()) {
            MW_show_log(QString("Failed to get admin access, cannot listen on port %1 without it").arg(Configs::dataManager->settingsRepo->dns_server_listen_port));
            return;
        }
    }
#endif

    auto ents = get_now_selected_list();
    auto ent = (_id < 0 && !ents.isEmpty()) ? Configs::dataManager->profilesRepo->GetProfile(ents.first()) : Configs::dataManager->profilesRepo->GetProfile(_id);
    if (ent == nullptr) return;

    if (select_mode) {
        emit profile_selected(ent->id);
        select_mode = false;
        refresh_status();
        return;
    }

    auto group = Configs::dataManager->groupsRepo->GetGroup(ent->gid);
    if (group == nullptr || group->archive) return;

    auto profile_start_stage2 = [=, this](const std::shared_ptr<Configs::Profile>& startEnt, bool showErrors) {
        auto result = Configs::BuildSingBoxConfig(startEnt);
        if (!result->error.isEmpty()) {
            if (showErrors) {
                runOnUiThread([=, this] { MessageBoxWarning(tr("BuildConfig return error"), result->error); });
            } else {
                MW_show_log(tr("BuildConfig return error: ") + result->error);
            }
            return false;
        }

        libcore::LoadConfigReq req;
        req.core_config = QJsonObject2QString(result->coreConfig, true).toStdString();
        req.tun_ipv4_cidr = result->tunIPv4CIDR.toStdString();
        req.disable_stats = Configs::dataManager->settingsRepo->disable_traffic_stats;
        req.xray_config = QJsonObject2QString(result->xrayConfig, true).toStdString();
        req.need_xray = !result->xrayConfig.isEmpty();
        if (!result->extraCoreData->path.isEmpty())
        {
            req.need_extra_process = true;
            req.extra_process_path = result->extraCoreData->path.toStdString();
            req.extra_process_args = result->extraCoreData->args.toStdString();
            req.extra_process_conf = result->extraCoreData->config.toStdString();
            req.extra_no_out = result->extraCoreData->noLog;
        }
        //
        bool rpcOK;
        QString error = defaultClient->Start(&rpcOK, req);
        if (!rpcOK) {
            return false;
        }
        if (!error.isEmpty()) {
            if (error.contains("configure tun interface")) {
                if (showErrors) {
                    runOnUiThread([=, this] {

                        QMessageBox msg(
                            QMessageBox::Information,
                            tr("Tun device misbehaving"),
                            tr("If you have trouble starting VPN, you can force reset Core process here and then try starting the profile again. The error is %1").arg(error),
                            QMessageBox::NoButton,
                            this
                        );
                        msg.addButton(tr("Reset"), QMessageBox::ActionRole);
                        auto cancel = msg.addButton(tr("Cancel"), QMessageBox::ActionRole);

                        msg.setDefaultButton(cancel);
                        msg.setEscapeButton(cancel);

                        int r = msg.exec() - 2;
                        if (r == 0) {
                            StopVPNProcess();
                        }
                    });
                } else {
                    MW_show_log(tr("Tun device misbehaving: ") + error);
                }
                return false;
            }
            if (showErrors) {
                runOnUiThread([=] { MessageBoxWarning("LoadConfig return error", error); });
            } else {
                MW_show_log(tr("LoadConfig return error: ") + error);
            }
            return false;
        }
        //
        Stats::trafficLooper->SetChainGroups(result->chainGroups);
        Stats::trafficLooper->loop_enabled = true;
        Stats::connection_lister->suspend = false;

        const int previousStartedId = Configs::dataManager->settingsRepo->started_id;
        Configs::dataManager->settingsRepo->UpdateStartedId(startEnt->id);
        running = startEnt;
        set_system_proxy(false);

        runOnUiThread([=, this] {
            refresh_status();
            QList<int> refreshIds{startEnt->id};
            if (previousStartedId >= 0 && previousStartedId != startEnt->id) {
                refreshIds << previousStartedId;
            }
            refresh_proxy_list(refreshIds);

            auto resp = NetworkRequestHelper::HttpGet("http://ip-api.com/json/", false, true);
            if (resp.error.isEmpty()) {
                QJsonDocument doc = QJsonDocument::fromJson(resp.data);
                if (doc.isObject()) {
                    QJsonObject obj = doc.object();
                    QString city = obj["city"].toString();
                    QString countryName = obj["country"].toString();
                    QString countryCode = obj["countryCode"].toString();
                    if (running) running->runningCountryInfo = QString("%1 %2, %3").arg(CountryCodeToFlag(countryCode), countryName, city);
                    refresh_status();
                }
            }
        });

        return true;
    };

    if (!mu_starting.tryLock()) {
        MessageBoxWarning(software_name, tr("Another profile is starting..."));
        return;
    }
    if (!mu_stopping.tryLock()) {
        MessageBoxWarning(software_name, tr("Another profile is stopping..."));
        mu_starting.unlock();
        return;
    }
    mu_stopping.unlock();

    // check core state
    if (!Configs::dataManager->settingsRepo->core_running) {
        runOnThread(
            [=, this] {
                MW_show_log(tr("Try to start the config, but the core has not listened to the RPC port, so restart it..."));
                core_process->start_profile_when_core_is_up = ent->id;
                core_process->Restart();
            },
            DS_cores);
        mu_starting.unlock();
        return; // let CoreProcess call profile_start when core is up
    }

    // timeout message
    auto restartMsgbox = new QMessageBox(QMessageBox::Question, software_name, tr("If there is no response for a long time, it is recommended to restart the software."),
                                         QMessageBox::Yes | QMessageBox::No, this);
    connect(restartMsgbox, &QMessageBox::accepted, this, [=,this] { MW_dialog_message(MwMessage::RestartProgram, {}); });
    auto restartMsgboxTimer = new MessageBoxTimer(this, restartMsgbox, 10000);

    runOnNewThread([=, this] {
        // stop current running
        if (running != nullptr) {
            profile_stop(false, false, true);
            mu_stopping.lock();
            mu_stopping.unlock();
        }

        if (!Configs::dataManager->settingsRepo->auto_switch_enabled) {
            MW_show_log(">>>>>>>> " + tr("Starting profile %1").arg(ent->outbound->DisplayTypeAndName()));
            if (!profile_start_stage2(ent, true)) {
                MW_show_log("<<<<<<<< " + tr("Failed to start profile %1").arg(ent->outbound->DisplayTypeAndName()));
            }
        } else {
            QSet<int> triedIds;
            auto currentEnt = ent;
            bool startedAndAvailable = false;

            while (currentEnt != nullptr) {
                triedIds.insert(currentEnt->id);
                MW_show_log(">>>>>>>> " + tr("Starting profile %1").arg(currentEnt->outbound->DisplayTypeAndName()));

                if (!profile_start_stage2(currentEnt, currentEnt->id == ent->id)) {
                    MW_show_log("<<<<<<<< " + tr("Failed to start profile %1").arg(currentEnt->outbound->DisplayTypeAndName()));
                    currentEnt->is_broken = true;
                    currentEnt->latency = -1;
                    Configs::dataManager->profilesRepo->Save(currentEnt);
                    refreshProfileAfterTest(currentEnt->id);
                    currentEnt = selectAutoSwitchCandidate(group, triedIds);
                    if (currentEnt != nullptr) {
                        MW_show_log(tr("Trying next server in group by speed: %1").arg(currentEnt->outbound->DisplayTypeAndName()));
                    }
                    continue;
                }

                QString healthError;
                int healthLatency = 0;
                if (healthCheckCurrentProfile(currentEnt, healthError, healthLatency)) {
                    if (healthLatency > 0) {
                        currentEnt->latency = healthLatency;
                        currentEnt->is_broken = false;
                    }
                    Configs::dataManager->profilesRepo->Save(currentEnt);
                    refreshProfileAfterTest(currentEnt->id);
                    MW_show_log("<<<<<<<< " + tr("Profile %1 is available (%2 ms)").arg(currentEnt->outbound->DisplayTypeAndName()).arg(healthLatency));
                    startedAndAvailable = true;
                    break;
                }

                MW_show_log("[Warn] " + tr("Profile %1 is unavailable after start: %2")
                    .arg(currentEnt->outbound->DisplayTypeAndName(), healthError));
                currentEnt->is_broken = true;
                currentEnt->latency = -1;
                Configs::dataManager->profilesRepo->Save(currentEnt);
                refreshProfileAfterTest(currentEnt->id);
                profile_stop(false, true, false);

                currentEnt = selectAutoSwitchCandidate(group, triedIds);
                if (currentEnt != nullptr) {
                    MW_show_log(tr("Switching to next server in group by speed: %1").arg(currentEnt->outbound->DisplayTypeAndName()));
                }
            }

            if (!startedAndAvailable) {
                const int previousStartedId = Configs::dataManager->settingsRepo->started_id;
                Configs::dataManager->settingsRepo->UpdateStartedId(-1919);
                MW_show_log("[Warn] " + tr("No available server found in this group."));
                if (previousStartedId >= 0) {
                    runOnUiThread([=, this] {
                        refresh_status();
                        refresh_proxy_list({previousStartedId});
                    });
                }
            }
        }
        mu_starting.unlock();
        // cancel timeout
        runOnUiThread([=] {
            restartMsgboxTimer->cancel();
            restartMsgboxTimer->deleteLater();
            restartMsgbox->deleteLater();
        });
    });
}

void MainWindow::profile_stop(bool crash, bool block, bool manual) {
    if (running == nullptr) {
        return;
    }
    auto id = running->id;

    auto profile_stop_stage2 = [=,this] {
        if (currentUnderTest.load()) {
            bool ok;
            defaultClient->StopTests(&ok);
            if (!ok) MW_show_log("Failed to stop profile tests!");
        }
        if (!crash) {
            bool rpcOK;
            QString error = defaultClient->Stop(&rpcOK);
            if (rpcOK && !error.isEmpty()) {
                runOnUiThread([=,this] { MessageBoxWarning(tr("Stop return error"), error); });
                return false;
            } else if (!rpcOK) {
                return false;
            }
        }
        set_system_proxy(true);
        return true;
    };

    if (!mu_stopping.tryLock()) {
        return;
    }

    UpdateConnectionListWithRecreate({});

    runOnNewThread([=, this] {
        Stats::trafficLooper->loop_enabled = false;
        Stats::connection_lister->suspend = true;
        Stats::trafficLooper->loop_mutex.lock();
        Stats::trafficLooper->UpdateAll();
        Stats::trafficLooper->loop_mutex.unlock();

        QMessageBox* restartMsgbox;
        MessageBoxTimer* restartMsgboxTimer;
        runOnUiThread([=, this, &restartMsgbox, &restartMsgboxTimer] {
            restartMsgbox = new QMessageBox(QMessageBox::Question, software_name, tr("If there is no response for a long time, it is recommended to restart the software."),
                             QMessageBox::Yes | QMessageBox::No, this);
            connect(restartMsgbox, &QMessageBox::accepted, this, [=] { MW_dialog_message(MwMessage::RestartProgram, {}); });
            restartMsgboxTimer = new MessageBoxTimer(this, restartMsgbox, 5000);
        }, true);

        // do stop
        MW_show_log(">>>>>>>> " + tr("Stopping profile %1").arg(running->outbound->DisplayTypeAndName()));
        if (!profile_stop_stage2()) {
            MW_show_log("<<<<<<<< " + tr("Failed to stop, please restart the program."));
        }

        if (manual) Configs::dataManager->settingsRepo->UpdateStartedId(-1919);
        running = nullptr;

        runOnUiThread([=, this, &restartMsgboxTimer, &restartMsgbox] {
            restartMsgboxTimer->cancel();
            restartMsgboxTimer->deleteLater();
            restartMsgbox->deleteLater();

            refresh_status();
            refresh_proxy_list({id});

            mu_stopping.unlock();
        }, true);
    }, block);
}


void MainWindow::markProfileBrokenAndSwitch(const std::shared_ptr<Configs::Profile>& profile, const QString& reason) {
    if (profile == nullptr) return;

    profile->is_broken = true;
    profile->latency = -1;
    Configs::dataManager->profilesRepo->Save(profile);
    runOnUiThread([this, id = profile->id] {
        refreshProfileAfterTest(id);
    });

    MW_show_log("[Warn] " + tr("Server %1 is broken (traffic blocked): %2").arg(profile->outbound->DisplayTypeAndName(), reason));

    // Immediately switch to next best candidate in group
    auto group = Configs::dataManager->groupsRepo->GetGroup(profile->gid);
    if (group == nullptr) group = Configs::dataManager->groupsRepo->CurrentGroup();
    if (group != nullptr) {
        QSet<int> triedIds;
        triedIds.insert(profile->id);
        auto nextCandidate = selectAutoSwitchCandidate(group, triedIds);
        if (nextCandidate != nullptr) {
            MW_show_log(tr("Auto-switching from broken server to: %1").arg(nextCandidate->outbound->DisplayTypeAndName()));
            runOnUiThread([this, nextId = nextCandidate->id] {
                profile_start(nextId);
            });
        } else {
            MW_show_log(tr("No backup servers available in group %1").arg(group->name));
        }
    }
}

void MainWindow::checkCurrentProfileTraffic() {
    if (Configs::dataManager->settingsRepo->prepare_exit) return;
    if (running == nullptr) return;
    if (!core_process || core_process->state() != QProcess::Running) return;
    // Neither TUN nor system proxy: the profile idles by the user's choice,
    // so there is no traffic to vouch for — never judge the server then.
    if (!Configs::dataManager->settingsRepo->spmode_vpn && !Configs::dataManager->settingsRepo->spmode_system_proxy) return;
    // A profile (re)start or stop is in flight (e.g. toggling TUN / system
    // proxy restarts it): the core is reloading, so a failed probe means nothing.
    if (!mu_starting.tryLock()) return;
    mu_starting.unlock();
    if (!mu_stopping.tryLock()) return;
    mu_stopping.unlock();

    bool expected = false;
    if (!trafficWatchdogRunning.compare_exchange_strong(expected, true)) {
        return;
    }

    // Deliberately not gated on speedtestRunning: a large group test runs for most of the
    // time and the watchdog must not go blind meanwhile. The core has one shared isRunning
    // flag and progress slot for SpeedTest, so a SpeedTest probe would reset it in the middle
    // of the group test; while groupSpeedtestActive is set the probe is a light URL test instead.
    auto currentProfile = running;
    runOnNewThread([this, currentProfile]() {
        bool anySuccess = false;
        QString lastError;
        int successfulLatency = 0;

        // Decided once per round so the probe kind does not flip midway.
        const bool groupTest = groupSpeedtestActive.load();
        std::vector<TrafficProbeTarget> targets;
        if (groupTest) {
            for (const char *lightUrl : kTrafficLightProbeUrls) targets.push_back({lightUrl, 0});
        } else {
            targets.assign(std::begin(kTrafficProbeTargets), std::end(kTrafficProbeTargets));
        }

        for (const auto& [url, minBytes] : targets) {
            if (running != currentProfile || Configs::dataManager->settingsRepo->prepare_exit) {
                trafficWatchdogRunning.store(false);
                return;
            }

            TrafficProbeOutcome outcome;
            if (groupTest) {
                outcome = probeTrafficByUrlTest(url);
            } else {
                // Handshake with speedtest_current_group: it raises groupSpeedtestActive and then waits
                // for this flag, so either it sees the download in flight or we see the group test.
                trafficDownloadProbeActive.store(true);
                if (groupSpeedtestActive.load()) {
                    // A group test started after this round chose its probe kind: the next round is light.
                    trafficDownloadProbeActive.store(false);
                    trafficWatchdogRunning.store(false);
                    return;
                }
                outcome = probeTrafficByDownload(url, minBytes);
                trafficDownloadProbeActive.store(false);
            }
            if (outcome.ok) {
                anySuccess = true;
                successfulLatency = outcome.latency;
                break;
            }
            lastError = outcome.error;
        }

        if (running == currentProfile && !Configs::dataManager->settingsRepo->prepare_exit) {
            if (trafficWatchdogProfileId != currentProfile->id) {
                trafficWatchdogProfileId = currentProfile->id;
                trafficWatchdogFailures = 0;
            }
            if (!anySuccess) {
                trafficWatchdogFailures++;
                const QString reason = lastError.isEmpty() ? "Foreign traffic check failed (Cloudflare/Google download did not complete)" : lastError;
                if (trafficWatchdogFailures < kTrafficWatchdogFailLimit) {
                    MW_show_log("[Warn] " + tr("Traffic check failed for %1 (%2/%3): %4")
                        .arg(currentProfile->outbound->DisplayTypeAndName())
                        .arg(trafficWatchdogFailures).arg(kTrafficWatchdogFailLimit).arg(reason));
                } else {
                    trafficWatchdogFailures = 0;
                    markProfileBrokenAndSwitch(currentProfile, reason);
                }
            } else {
                trafficWatchdogFailures = 0;
                if (currentProfile->is_broken) {
                    currentProfile->is_broken = false;
                    if (successfulLatency > 0) currentProfile->latency = successfulLatency;
                    Configs::dataManager->profilesRepo->Save(currentProfile);
                    runOnUiThread([this, id = currentProfile->id] {
                        refreshProfileAfterTest(id);
                    });
                }
            }
        }

        trafficWatchdogRunning.store(false);
    });
}
