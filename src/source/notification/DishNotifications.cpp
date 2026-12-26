// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/notification/DishNotifications.h"

#include <algorithm>
#include <utility>

namespace dish::source {

DishNotifications::DishNotifications(QObject* parent) : QObject(parent) {}

int DishNotifications::defaultDurationForSeverity(models::DishNotification::Severity severity) {
    switch (severity) {
    case models::DishNotification::Severity::Info:
    case models::DishNotification::Severity::Success:
        return models::DishNotification::kDurationShortMs;
    case models::DishNotification::Severity::Warn:
    case models::DishNotification::Severity::Error:
        return models::DishNotification::kDurationLongMs;
    }
    return models::DishNotification::kDurationShortMs;
}

int DishNotifications::post(models::DishNotification notification) {
    // Assigned centrally so callers hand us a literal struct without threading a
    // counter through every emit site.
    const int id = nextId_++;
    notification.id = id;
    if (notification.durationMs == kUseSeverityDefault) {
        notification.durationMs = defaultDurationForSeverity(notification.severity);
    }
    posts_.push(notification);
    emit notificationPosted(notification);
    return id;
}

int DishNotifications::postWithAction(models::DishNotification notification,
                                      std::function<void()> onAction) {
    if (!onAction || notification.actionLabel.isEmpty()) {
        notification.actionLabel.clear();
        notification.actionToken.clear();
        return post(std::move(notification));
    }
    const int id = nextId_++;
    notification.id = id;
    if (notification.durationMs == kUseSeverityDefault) {
        notification.durationMs = defaultDurationForSeverity(notification.severity);
    }
    const QString token = QStringLiteral("toast-action:%1").arg(id);
    notification.actionToken = token;

    while (static_cast<int>(actionOrder_.size()) >= kChannelCapacity) {
        actions_.erase(actionOrder_.front());
        actionOrder_.pop_front();
    }
    actions_[token] = RegisteredAction{id, std::move(onAction)};
    actionOrder_.push_back(token);

    posts_.push(notification);
    emit notificationPosted(notification);
    return id;
}

bool DishNotifications::invokeAction(const QString& actionToken) {
    const auto it = actions_.find(actionToken);
    if (it == actions_.end()) { return false; }
    const int id = it->second.notificationId;
    auto callback = std::move(it->second.callback);
    actions_.erase(it);
    actionOrder_.erase(std::remove(actionOrder_.begin(), actionOrder_.end(), actionToken),
                       actionOrder_.end());
    dismiss(id);
    if (callback) { callback(); }
    return true;
}

int DishNotifications::postError(const QString& message) {
    models::DishNotification n;
    n.severity = models::DishNotification::Severity::Error;
    n.kind = QStringLiteral("error");
    n.message = message;
    n.durationMs = kUseSeverityDefault;
    return post(std::move(n));
}

void DishNotifications::pruneActionForId(int id) {
    for (auto it = actions_.begin(); it != actions_.end();) {
        if (it->second.notificationId == id) {
            const QString token = it->first;
            it = actions_.erase(it);
            actionOrder_.erase(std::remove(actionOrder_.begin(), actionOrder_.end(), token),
                               actionOrder_.end());
        } else {
            ++it;
        }
    }
}

void DishNotifications::dismiss(int id) {
    pruneActionForId(id);
    dismissals_.push(id);
    emit notificationDismissed(id);
}

} // namespace dish::source
