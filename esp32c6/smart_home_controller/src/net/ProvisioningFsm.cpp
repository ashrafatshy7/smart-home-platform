#include "ProvisioningFsm.h"

#include "../core/Types.h"

namespace sc {

const char* toString(ProvState s) {
  switch (s) {
    case ProvState::Idle: return "IDLE";
    case ProvState::Unconfigured: return "UNCONFIGURED";
    case ProvState::SmartConfig: return "SMARTCONFIG_MODE";
    case ProvState::SoftAp: return "SOFTAP_MODE";
    case ProvState::WifiConnecting: return "WIFI_CONNECTING";
    case ProvState::WifiConnected: return "WIFI_CONNECTED";
    case ProvState::DeviceRegistering: return "DEVICE_REGISTERING";
    case ProvState::Ready: return "READY";
    case ProvState::Reconnecting: return "RECONNECTING";
    case ProvState::Error: return "ERROR";
  }
  return "?";
}

uint32_t backoffDelayMs(uint8_t attempt, uint32_t minMs, uint32_t maxMs, uint32_t random) {
  if (attempt == 0) attempt = 1;
  uint32_t d = minMs;
  for (uint8_t i = 1; i < attempt && d < maxMs; ++i) d = d > maxMs / 2 ? maxMs : d * 2;
  if (d > maxMs) d = maxMs;
  const uint32_t jitterSpan = d / 10;
  return d + (jitterSpan ? random % (jitterSpan + 1) : 0);
}

void ProvisioningFsm::setState(ProvState s, uint32_t nowMs) {
  if (s == state_) return;
  state_ = s;
  sinceMs_ = nowMs;
  phase_ = Phase::None;
  ++revision_;
}

void ProvisioningFsm::setPhase(Phase p) {
  if (p == phase_) return;
  phase_ = p;
  ++revision_;
}

void ProvisioningFsm::begin(ProvisioningPort& port, const Settings& s, uint32_t nowMs) {
  port_ = &port;
  s_ = s;
  if (port_->hasSavedCredentials()) {
    port_->connectSaved();
    attemptRunning_ = true;
    attemptStartMs_ = nowMs;
    setState(ProvState::WifiConnecting, nowMs);
  } else {
    setState(ProvState::Unconfigured, nowMs);
    if (s_.softApWhenUnconfigured) enterSoftAp(nowMs);
  }
}

void ProvisioningFsm::request(ProvMode mode, uint32_t nowMs) {
  if (!port_) return;
  if (mode == ProvMode::SmartConfig) enterSmartConfig(nowMs);
  else enterSoftAp(nowMs);
}

void ProvisioningFsm::stopProvisioningServices() {
  if (smartConfigRunning_) {
    port_->stopSmartConfig();
    smartConfigRunning_ = false;
  }
  if (softApRunning_) {
    port_->stopSoftAp();
    softApRunning_ = false;
  }
}

void ProvisioningFsm::fail(const char* why) {
  lastError_ = why;
  stopProvisioningServices();
  port_->discardPending();
}

// Closing AP mode takes about a second. The main loop, which also stops the
// shutters, must not wait for it: the new mode starts from tick().
bool ProvisioningFsm::startLater(ProvMode mode, uint32_t nowMs) {
  startWaiting_ = port_->closing();
  if (!startWaiting_) return false;
  waitingMode_ = mode;
  port_->disconnectStation();  // also a connection that waits for the same moment
  setState(ProvState::Idle, nowMs);
  return true;
}

void ProvisioningFsm::linkLost(uint32_t nowMs) {
  unlinked_ = false;
  lastError_ = "Wi-Fi connection lost";
  attempt_ = 0;
  attemptRunning_ = false;
  nextAttemptMs_ = nowMs;  // first retry at once
  setState(ProvState::Reconnecting, nowMs);
}

void ProvisioningFsm::commit(uint32_t nowMs) {
  unsaved_ = !port_->commitPending();
  if (!unsaved_) return;
  lastError_ = "the new Wi-Fi network could not be saved";
  saveAtMs_ = nowMs + s_.saveRetryMs;
}

void ProvisioningFsm::enterSmartConfig(uint32_t nowMs) {
  stopProvisioningServices();
  port_->discardPending();
  attemptRunning_ = false;
  if (startLater(ProvMode::SmartConfig, nowMs)) return;
  if (!port_->startSmartConfig()) {
    fail("EZ mode could not start");
    setState(ProvState::Error, nowMs);
    return;
  }
  smartConfigRunning_ = true;
  lastError_ = "";
  setState(ProvState::Idle, nowMs);  // force a fresh state entry when restarting the same mode
  setState(ProvState::SmartConfig, nowMs);
  setPhase(Phase::Listening);
  deadlineMs_ = nowMs + s_.smartConfigTimeoutMs;
}

void ProvisioningFsm::enterSoftAp(uint32_t nowMs) {
  stopProvisioningServices();
  port_->discardPending();
  attemptRunning_ = false;
  if (startLater(ProvMode::SoftAp, nowMs)) return;
  if (!port_->startSoftAp()) {
    fail("AP mode could not start");
    setState(ProvState::Error, nowMs);
    return;
  }
  softApRunning_ = true;
  if (state_ != ProvState::SmartConfig) lastError_ = "";  // keep the EZ-mode error after a fallback
  setState(ProvState::Idle, nowMs);
  setState(ProvState::SoftAp, nowMs);
  setPhase(Phase::Listening);
  deadlineMs_ = nowMs + s_.softApTimeoutMs;
  extended_ = false;
}

void ProvisioningFsm::cancelProvisioning(uint32_t nowMs) {
  if (!provisioning() && !startWaiting_) return;
  startWaiting_ = false;
  if (phase_ == Phase::Succeeded) closePairingWindow();
  stopProvisioningServices();
  port_->discardPending();
  restorePrevious(nowMs);
}

void ProvisioningFsm::failSmartConfig(const char* why, uint32_t nowMs) {
  lastError_ = why;
  stopProvisioningServices();
  port_->discardPending();
  if (s_.fallbackToSoftAp) enterSoftAp(nowMs);
  else restorePrevious(nowMs);
}

void ProvisioningFsm::restorePrevious(uint32_t nowMs) {
  attempt_ = 0;
  if (port_->hasSavedCredentials()) {
    port_->connectSaved();
    attemptRunning_ = true;
    attemptStartMs_ = nowMs;
    setState(ProvState::WifiConnecting, nowMs);
  } else {
    attemptRunning_ = false;
    port_->disconnectStation();
    setState(ProvState::Unconfigured, nowMs);
  }
}

void ProvisioningFsm::connected(uint32_t nowMs) {
  attempt_ = 0;
  attemptRunning_ = false;
  connectedEvent_ = true;
  unlinked_ = false;
  setState(ProvState::WifiConnected, nowMs);
  setState(pairingOpen_ ? ProvState::DeviceRegistering : ProvState::Ready, nowMs);
}

void ProvisioningFsm::scheduleReconnect(uint32_t nowMs) {
  attemptRunning_ = false;
  port_->disconnectStation();
  if (attempt_ < 250) ++attempt_;
  nextAttemptMs_ = nowMs + backoffDelayMs(attempt_, s_.backoffMinMs, s_.backoffMaxMs, port_->random32());
  setState(ProvState::Reconnecting, nowMs);
  ++revision_;
}

void ProvisioningFsm::openPairingWindow(uint32_t nowMs) {
  pairingOpen_ = true;
  pairingUntilMs_ = nowMs + s_.pairingWindowMs;
  ++revision_;
}

void ProvisioningFsm::onClaimed(uint32_t nowMs) {
  closePairingWindow();
  ++revision_;
  if (state_ == ProvState::DeviceRegistering) setState(ProvState::Ready, nowMs);
}

// ------------------------------------------------------------ events

void ProvisioningFsm::onStaConnected(uint32_t nowMs) {
  switch (state_) {
    case ProvState::SmartConfig:
      if (phase_ == Phase::Verifying) {
        setPhase(Phase::Succeeded);
        phaseDeadlineMs_ = nowMs + s_.ackWaitMs;
        // The app gets the first ack at once and claims right away, while the
        // device still repeats the ack for about 3 s: it must be let in already.
        openPairingWindow(nowMs);
      }
      break;
    case ProvState::WifiConnecting:
    case ProvState::Reconnecting:
      connected(nowMs);
      break;
    default:
      break;  // SoftAP reports through onSoftApSuccess; connected states need nothing
  }
}

void ProvisioningFsm::onStaDisconnected(LinkFailure why, uint32_t nowMs) {
  if (why != LinkFailure::None) lastFailure_ = why;
  switch (state_) {
    case ProvState::SmartConfig:
      if (phase_ == Phase::Verifying && why == LinkFailure::WrongPassword) failSmartConfig("wrong Wi-Fi password", nowMs);
      else if (phase_ == Phase::Succeeded) {
        closePairingWindow();
        failSmartConfig("the connection was lost", nowMs);
      }
      break;
    case ProvState::WifiConnecting:
    case ProvState::Reconnecting:
      // A disconnect we caused ourselves (why == None) does not end the attempt.
      if (attemptRunning_ && why != LinkFailure::None) {
        lastError_ = why == LinkFailure::WrongPassword    ? "wrong Wi-Fi password"
                     : why == LinkFailure::NetworkNotFound ? "Wi-Fi network not found"
                                                           : "could not join the Wi-Fi network";
        scheduleReconnect(nowMs);
      }
      break;
    case ProvState::WifiConnected:
    case ProvState::DeviceRegistering:
    case ProvState::Ready:
      linkLost(nowMs);
      break;
    default:
      break;  // AP mode: tick() looks at the link when the mode ends
  }
}

void ProvisioningFsm::onSmartConfigCredentials(bool valid, uint32_t nowMs) {
  if (state_ != ProvState::SmartConfig || phase_ != Phase::Listening) return;
  if (!valid) {
    failSmartConfig("invalid Wi-Fi settings received", nowMs);
    return;
  }
  setPhase(Phase::Verifying);
  phaseDeadlineMs_ = nowMs + s_.verifyTimeoutMs;
}

void ProvisioningFsm::onSmartConfigAckSent(uint32_t nowMs) {
  if (state_ != ProvState::SmartConfig || phase_ != Phase::Succeeded) return;
  phaseDeadlineMs_ = nowMs;  // finish in this tick
  tick(nowMs);
}

void ProvisioningFsm::onSoftApCredentials(uint32_t nowMs) {
  (void)nowMs;
  if (state_ == ProvState::SoftAp && phase_ == Phase::Listening) setPhase(Phase::Verifying);
}

void ProvisioningFsm::onSoftApSuccess(uint32_t nowMs) {
  if (state_ != ProvState::SoftAp || phase_ == Phase::Succeeded) return;
  commit(nowMs);
  setPhase(Phase::Succeeded);
  phaseDeadlineMs_ = nowMs + s_.softApLingerMs;
  openPairingWindow(nowMs);  // the app may claim before the access point is closed
}

void ProvisioningFsm::onSoftApFailure(LinkFailure why, uint32_t nowMs) {
  (void)nowMs;
  if (state_ != ProvState::SoftAp) return;
  lastFailure_ = why;
  lastError_ = why == LinkFailure::WrongPassword ? "wrong Wi-Fi password"
               : why == LinkFailure::NetworkNotFound ? "Wi-Fi network not found"
                                                    : "could not join the Wi-Fi network";
  port_->discardPending();
  setPhase(Phase::Listening);  // the app may send corrected credentials
  ++revision_;
}

// ------------------------------------------------------------ time

void ProvisioningFsm::tick(uint32_t nowMs) {
  if (!port_) return;

  if (pairingOpen_ && timeReached(nowMs, pairingUntilMs_)) {
    closePairingWindow();
    ++revision_;
    if (state_ == ProvState::DeviceRegistering) setState(ProvState::Ready, nowMs);
  }

  if (unsaved_ && timeReached(nowMs, saveAtMs_)) {
    commit(nowMs);
    if (!unsaved_) lastError_ = "";
    ++revision_;
  }

  switch (state_) {
    case ProvState::Idle:
      if (startWaiting_ && !port_->closing()) request(waitingMode_, nowMs);
      break;

    // The events of the driver can be lost (full queue). What counts is the link.
    case ProvState::WifiConnected:
    case ProvState::DeviceRegistering:
    case ProvState::Ready:
      if (port_->linked()) {
        unlinked_ = false;
      } else if (!unlinked_) {
        unlinked_ = true;
        unlinkedSinceMs_ = nowMs;
      } else if (elapsedMs(nowMs, unlinkedSinceMs_) >= s_.linkLostMs) {
        linkLost(nowMs);
      }
      break;

    case ProvState::SmartConfig:
      if (phase_ == Phase::Listening && timeReached(nowMs, deadlineMs_)) {
        failSmartConfig("EZ mode timed out", nowMs);
      } else if (phase_ == Phase::Verifying && timeReached(nowMs, phaseDeadlineMs_)) {
        failSmartConfig("could not join the Wi-Fi network", nowMs);
      } else if (phase_ == Phase::Succeeded && timeReached(nowMs, phaseDeadlineMs_)) {
        stopProvisioningServices();
        commit(nowMs);
        connected(nowMs);
      }
      break;

    case ProvState::SoftAp:
      if (phase_ == Phase::Succeeded) {
        if (timeReached(nowMs, phaseDeadlineMs_)) {
          stopProvisioningServices();  // the station stays connected to the new network
          if (port_->linked()) connected(nowMs);
          else linkLost(nowMs);  // it dropped in the last seconds
        }
      } else if (timeReached(nowMs, deadlineMs_)) {
        if (phase_ == Phase::Verifying && !extended_) {
          extended_ = true;  // let the running attempt finish, once
          deadlineMs_ = nowMs + s_.verifyTimeoutMs;
        } else {
          lastError_ = "AP mode timed out";
          stopProvisioningServices();
          port_->discardPending();
          restorePrevious(nowMs);
        }
      }
      break;

    case ProvState::WifiConnecting:
      if (attemptRunning_ && elapsedMs(nowMs, attemptStartMs_) >= s_.connectTimeoutMs) {
        lastError_ = "Wi-Fi connection timed out";
        scheduleReconnect(nowMs);
      }
      break;

    case ProvState::Reconnecting:
      if (!attemptRunning_ && timeReached(nowMs, nextAttemptMs_)) {
        port_->connectSaved();
        attemptRunning_ = true;
        attemptStartMs_ = nowMs;
        ++revision_;
      } else if (attemptRunning_ && elapsedMs(nowMs, attemptStartMs_) >= s_.connectTimeoutMs) {
        lastError_ = "Wi-Fi connection timed out";
        scheduleReconnect(nowMs);
      }
      break;

    case ProvState::Error:
      if (elapsedMs(nowMs, sinceMs_) >= s_.errorRecoveryMs) restorePrevious(nowMs);
      break;

    default:
      break;
  }
}

uint32_t ProvisioningFsm::remainingS(uint32_t nowMs) const {
  auto left = [nowMs](uint32_t at) -> uint32_t {
    const int32_t d = static_cast<int32_t>(at - nowMs);
    return d > 0 ? static_cast<uint32_t>(d + 999) / 1000 : 0;
  };
  switch (state_) {
    case ProvState::SmartConfig:
      return phase_ == Phase::Listening ? left(deadlineMs_) : left(phaseDeadlineMs_);
    case ProvState::SoftAp:
      return left(deadlineMs_);
    case ProvState::Reconnecting:
      return attemptRunning_ ? 0 : left(nextAttemptMs_);
    default:
      return pairingOpen_ ? left(pairingUntilMs_) : 0;
  }
}

}  // namespace sc
