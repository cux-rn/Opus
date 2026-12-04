// SPDX-License-Identifier: GPL-3.0-or-later
#include "SpringValue.h"

#include <QtCore/QAbstractAnimation>
#include <QtCore/QElapsedTimer>

#include <algorithm>

namespace opus::design {

namespace {
constexpr double kMaxFrameSeconds = 0.05; // clamp long frames so a hitch does not fling the spring
constexpr double kPositionEpsilon = 1e-3;
constexpr double kVelocityEpsilon = 1e-2;
} // namespace

/// Drives a SpringValue from Qt's animation timer, which the Qt Quick render loop ties to vsync.
/// Uses QElapsedTimer for sub-millisecond frame deltas so 120–240 Hz displays do not suffer from
/// 1 ms integer quantization sawtooth.
class SpringTicker final : public QAbstractAnimation {
public:
    explicit SpringTicker(SpringValue* owner)
        : QAbstractAnimation(owner)
        , m_owner(owner) {}

    [[nodiscard]] int duration() const override { return -1; }

protected:
    void updateCurrentTime(int /*currentTime*/) override {
        if (!m_elapsed.isValid()) {
            m_elapsed.start();
            return;
        }
        const qint64 ns = m_elapsed.nsecsElapsed();
        if (ns <= 0) {
            return;
        }
        m_elapsed.restart();
        m_owner->advance(static_cast<double>(ns) * 1e-9);
    }

    void updateState(State newState, State oldState) override {
        Q_UNUSED(oldState);
        if (newState == Running) {
            m_elapsed.start();
        } else {
            m_elapsed.invalidate();
        }
    }

private:
    SpringValue* m_owner;
    QElapsedTimer m_elapsed;
};

SpringValue::SpringValue(QObject* parent)
    : QObject(parent)
    , m_ticker(new SpringTicker(this)) {}

SpringValue::~SpringValue() = default;

void SpringValue::setTarget(double target) {
    if (qFuzzyCompare(m_target, target)) {
        return;
    }
    m_target = target;
    emit targetChanged();
    if (!m_complete || !m_animated) {
        // Before the component is complete the first target is the resting position.
        snap(target);
        return;
    }
    startIfNeeded();
}

void SpringValue::setResponse(double response) {
    response = std::max(response, 0.01);
    if (qFuzzyCompare(m_params.response, response)) {
        return;
    }
    m_params.response = response;
    m_coefficients = core::coefficientsFor(m_params);
    emit parametersChanged();
}

void SpringValue::setDampingRatio(double dampingRatio) {
    dampingRatio = std::max(dampingRatio, 0.05);
    if (qFuzzyCompare(m_params.dampingRatio, dampingRatio)) {
        return;
    }
    m_params.dampingRatio = dampingRatio;
    m_coefficients = core::coefficientsFor(m_params);
    emit parametersChanged();
}

void SpringValue::setAnimated(bool animated) {
    if (m_animated == animated) {
        return;
    }
    m_animated = animated;
    emit animatedChanged();
    if (!m_animated) {
        snap(m_target);
    }
}

bool SpringValue::running() const {
    return m_ticker->state() == QAbstractAnimation::Running;
}

void SpringValue::snap(double position) {
    const bool wasRunning = running();
    m_ticker->stop();
    const bool targetMoved = !qFuzzyCompare(m_target, position);
    m_target = position;
    m_state = {position, 0.0};
    if (targetMoved) {
        emit targetChanged();
    }
    emit valueChanged();
    if (wasRunning) {
        emit runningChanged();
    }
}

void SpringValue::componentComplete() {
    m_complete = true;
    m_state = {m_target, 0.0};
    emit valueChanged();
}

void SpringValue::advance(double dt) {
    core::stepSpring(m_state, m_target, m_coefficients, std::min(dt, kMaxFrameSeconds));
    if (core::isSettled(m_state, m_target, kPositionEpsilon, kVelocityEpsilon)) {
        m_state = {m_target, 0.0};
        emit valueChanged();
        stop();
        return;
    }
    emit valueChanged();
}

void SpringValue::startIfNeeded() {
    if (running() || core::isSettled(m_state, m_target, kPositionEpsilon, kVelocityEpsilon)) {
        return;
    }
    m_ticker->start();
    emit runningChanged();
}

void SpringValue::stop() {
    if (!running()) {
        return;
    }
    m_ticker->stop();
    emit runningChanged();
}

} // namespace opus::design
