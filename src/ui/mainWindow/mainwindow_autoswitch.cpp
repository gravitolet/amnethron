#include "include/ui/mainwindow.h"

#include <QCheckBox>
#include <QSignalBlocker>
#include <cmath>

#include "include/api/RPC.h"
#include "include/configs/common/Outbound.h"
#include "include/database/GroupsRepo.h"
#include "include/database/ProfilesRepo.h"
#include "include/engine/connection/ConnectionManager.h"
#include "include/engine/tests/TestRunner.h"
#include "include/global/Configs.hpp"
#include "include/global/Logger.hpp"
#include "include/global/Utils.hpp"
#include "include/ui/utils/ProfilesTableModel.h"

namespace {
    double speedScore(const Configs::Profile &profile) {
        const auto down = Configs::bitrateToBps(profile.dl_speed);
        const auto up = Configs::bitrateToBps(profile.ul_speed);
        return down > 0 && up > 0 && std::isfinite(down * up) ? down * up : 0;
    }

    // A quick 204 may succeed even when the server stalls after the first few KiB.
    // A cancelled probe or an IPC failure says nothing about the server.
    enum class ProbeResult { Ok, Failed, Unknown };

    ProbeResult probeRunningServer() {
        if (!API::defaultClient) return ProbeResult::Unknown;
        struct Target { const char *url; qint64 minimum; };
        constexpr Target targets[] = {
            {"https://speed.cloudflare.com/__down?bytes=131072", 131072},
            {"https://www.google.com/", 32768},
        };
        for (const auto &target : targets) {
            libcore::SpeedTestRequest request;
            request.test_current = true;
            request.use_default_outbound = true;
            request.simple_download = true;
            request.simple_download_addr = target.url;
            request.timeout_ms = 8000;
            bool ok = false;
            const auto response = API::defaultClient->SpeedTest(&ok, request, nullptr, 12000);
            if (!ok || response.results.empty()) return ProbeResult::Unknown;
            const auto &result = response.results.front();
            if (result.cancelled.value()) return ProbeResult::Unknown;
            if (result.error.value().empty() && result.dl_bytes.value() >= target.minimum) return ProbeResult::Ok;
        }
        return ProbeResult::Failed;
    }
}

void MainWindow::setupAutoSwitch() {
    connect(profilesTableModel, &ProfilesTableModel::autoSwitchSelectionChanged, this, &MainWindow::refreshAutoSelection);
    connect(ui->checkBox_AutoSwitchAll, &QCheckBox::clicked, this, [this](bool checked) {
        auto group = Configs::dataManager->groupsRepo->CurrentGroup();
        if (!group) return;
        {
            QMutexLocker locker(&group->mutex);
            group->auto_switch_profiles.clear();
            if (checked) group->auto_switch_profiles = QSet<int>(group->profiles.cbegin(), group->profiles.cend());
        }
        Configs::dataManager->groupsRepo->Save(group);
        refreshAutoSelection();
        ui->profilesTableView->viewport()->update();
    });
    connect(ui->checkBox_AutoSwitch, &QCheckBox::clicked, this, [this](bool checked) {
        Configs::dataManager->settingsRepo->auto_switch_enabled = checked;
        Configs::dataManager->settingsRepo->Save();
        m_trafficFailures = 0;
        if (checked) checkTraffic();
    });
    m_autoSpeed = new QTimer(this);
    connect(m_autoSpeed, &QTimer::timeout, this, [this] {
        if (tests()->isRunning() || m_trafficCheck || Configs::dataManager->settingsRepo->prepare_exit) return;
        auto &groups = *Configs::dataManager->groupsRepo;
        const auto active = runningSnapshot();
        const auto group = active ? groups.GetGroup(active->gid) : groups.CurrentGroup();
        if (group && !group->archive) testGroupSpeed(group->AutoSwitchProfiles(), false, false);
    });
    auto *watchdog = new QTimer(this);
    connect(watchdog, &QTimer::timeout, this, &MainWindow::checkTraffic);
    watchdog->start(15000);
    connect(connection(), &Engine::ConnectionManager::startDispatching, this, [this] {
        ++m_connectionGeneration;
        m_trafficFailures = 0;
    }, Qt::DirectConnection);
    connect(connection(), &Engine::ConnectionManager::stopFinished, this, [this] {
        ++m_connectionGeneration;
        m_trafficFailures = 0;
    });
    connect(connection(), &Engine::ConnectionManager::startFinished, this,
            [this](quint64, int id, StartOutcome outcome, const QString &) {
        if (outcome == StartOutcome::Started) {
            QTimer::singleShot(1000, this, &MainWindow::checkTraffic);
        } else if (outcome == StartOutcome::StartFailed || outcome == StartOutcome::BuildFailed) {
            QTimer::singleShot(0, this, [this, id, generation = m_connectionGeneration] {
                if (generation == m_connectionGeneration && connection()->connectionState() == ConnectionState::Idle)
                    switchServer(id, true);
            });
        }
    }, Qt::DirectConnection);
    syncAutoSwitch();
    refreshAutoSelection();
}

void MainWindow::syncAutoSwitch() {
    if (!m_autoSpeed) return;
    const auto &settings = *Configs::dataManager->settingsRepo;
    ui->checkBox_AutoSwitch->setChecked(settings.auto_switch_enabled);
    const int minutes = settings.auto_speedtest_update;
    if (minutes < 5 || minutes > 10080) m_autoSpeed->stop();
    else if (!m_autoSpeed->isActive() || m_autoSpeed->interval() != minutes * 60000)
        m_autoSpeed->start(minutes * 60000);
}

void MainWindow::refreshAutoSelection() {
    const auto group = Configs::dataManager->groupsRepo->CurrentGroup();
    auto *box = ui->checkBox_AutoSwitchAll;
    const QSignalBlocker blocker(box);
    const auto count = group ? group->Profiles().size() : 0;
    const auto selected = group ? group->AutoSwitchProfiles().size() : 0;
    box->setEnabled(count > 0);
    box->setCheckState(!selected ? Qt::Unchecked : selected == count ? Qt::Checked : Qt::PartiallyChecked);
    box->setToolTip(tr("Selected for auto-switch: %1 of %2").arg(selected).arg(count));
}

void MainWindow::testGroupSpeed(const QList<int> &ids, bool current, bool interactive) {
    if ((!current && ids.isEmpty()) || Configs::dataManager->settingsRepo->prepare_exit) return;
    // The core has a single SpeedTest progress stream. Defer a manual request while the
    // watchdog owns it, without blocking the event loop or testing a different connection.
    if (m_trafficCheck) {
        QTimer::singleShot(200, this, [this, ids, current, interactive, generation = m_connectionGeneration] {
            if (generation == m_connectionGeneration) testGroupSpeed(ids, current, interactive);
        });
        return;
    }
    const auto active = runningSnapshot();
    const auto id = active ? active->id : -1;
    const auto generation = m_connectionGeneration;
    const QPointer<MainWindow> window(this);
    // TestRunner also calls onFinished synchronously when a session is refused.
    const auto accepted = std::make_shared<bool>(false);
    *accepted = tests()->runSpeedTests(ids, current, [window, id, generation, accepted] {
        runOnUiThread([window, id, generation, accepted] {
            if (!window || !*accepted || id < 0 || generation != window->m_connectionGeneration) return;
            window->switchServer(id, false);
        });
    }, interactive);
}

void MainWindow::checkTraffic() {
    const auto &settings = *Configs::dataManager->settingsRepo;
    if (!settings.auto_switch_enabled || settings.prepare_exit || m_trafficCheck || tests()->isRunning()) return;
    const auto active = runningSnapshot();
    if (!active || connection()->connectionState() != ConnectionState::Running) return;
    m_trafficCheck = true;
    runOnNewThread([window = QPointer<MainWindow>(this), generation = m_connectionGeneration, id = active->id] {
        const auto result = probeRunningServer();
        runOnUiThread([window, generation, id, result] {
            if (!window) return;
            window->m_trafficCheck = false;
            if (generation != window->m_connectionGeneration || window->tests()->isRunning()) return;
            const auto current = window->runningSnapshot();
            if (!current || current->id != id || !Configs::dataManager->settingsRepo->auto_switch_enabled) return;
            if (result == ProbeResult::Ok) {
                window->m_trafficFailures = 0;
                if (current->is_broken) {
                    current->is_broken = false;
                    current->SetLatency(0);
                    Configs::dataManager->profilesRepo->Save(current);
                    window->refresh_proxy_list({id});
                }
            } else if (result == ProbeResult::Failed && ++window->m_trafficFailures >= 3) {
                window->m_trafficFailures = 0;
                window->switchServer(id, true);
            }
        });
    });
}

void MainWindow::switchServer(int id, bool failed) {
    auto &db = *Configs::dataManager;
    if (select_mode || !db.settingsRepo->auto_switch_enabled || db.settingsRepo->prepare_exit) return;
    const auto active = runningSnapshot();
    if (active && active->id != id) return;
    if (!failed && (!active || connection()->connectionState() != ConnectionState::Running)) return;
    const auto current = db.profilesRepo->GetProfile(id);
    if (!current) return;
    const auto group = db.groupsRepo->GetGroup(current->gid);
    if (!group || group->archive) return;
    if (failed) {
        current->is_broken = true;
        current->SetLatency(-1);
        db.profilesRepo->Save(current);
        refresh_proxy_list({id});
    }
    // Highest download x upload, then lowest measured latency, then untested in group order.
    std::shared_ptr<Configs::Profile> best;
    double score = 0;
    for (const auto &p : db.profilesRepo->GetProfileBatch(group->AutoSwitchProfiles())) {
        if (!p || p->id == id || p->gid != current->gid || p->is_broken || p->IsUnavailable() || p->latency == Configs::kLatencyStalled
            || !p->outbound || p->outbound->invalid || p->type == "direct") continue;
        const auto next = speedScore(*p);
        if (!best || next > score || (score == 0 && p->latency > 0 && (best->latency <= 0 || p->latency < best->latency))) {
            best = p;
            score = next;
        }
    }
    if (!best) return;
    if (!failed) {
        const auto before = speedScore(*current);
        if (score <= before || score * 100 < before * (100.0 + db.settingsRepo->auto_switch_speed_threshold)) return;
    }
    MW_show_log(tr("Auto-switch to %1").arg(best->outbound->DisplayTypeAndName()));
    connection()->start(StartRequest{best->id, false});
}
