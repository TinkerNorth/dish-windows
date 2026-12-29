// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "update/UpdateManifestJson.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QUrl>

namespace dish::update {

namespace {

// releaseNotesUrl is advisory: a bad value is DROPPED, not fatal, because the
// notes link must never be able to take the whole update check down.
std::string sanitizedNotesUrl(const QJsonObject& root) {
    const QJsonValue value = root.value(QLatin1String("releaseNotesUrl"));
    if (!value.isString()) { return {}; }
    const QUrl url(value.toString(), QUrl::StrictMode);
    if (!url.isValid() || url.scheme() != QLatin1String("https") ||
        url.host() != QLatin1String("github.com")) {
        return {};
    }
    return value.toString().toStdString();
}

} // namespace

std::variant<UpdateManifest, ManifestError> parseUpdateManifestJson(const QByteArray& body) {
    if (body.size() > kManifestMaxBytes) { return ManifestError::Oversize; }

    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        return ManifestError::BadJson;
    }
    const QJsonObject root = doc.object();

    UpdateManifest m;
    const QJsonValue schema = root.value(QLatin1String("schema"));
    m.schema = schema.isDouble() ? schema.toInt(-1) : -1;
    m.product = root.value(QLatin1String("product")).toString().toStdString();
    m.channel = root.value(QLatin1String("channel")).toString().toStdString();
    m.version = root.value(QLatin1String("version")).toString().toStdString();
    m.minimumSupportedVersion =
        root.value(QLatin1String("minimumSupportedVersion")).toString().toStdString();
    m.publishedAt = root.value(QLatin1String("publishedAt")).toString().toStdString();
    m.releaseNotesUrl = sanitizedNotesUrl(root);

    const QJsonValue assets = root.value(QLatin1String("assets"));
    const QJsonValue setup = assets.toObject().value(QLatin1String(kSetupAssetName));
    const bool hasSetup = setup.isObject();
    if (hasSetup) {
        const QJsonObject setupObj = setup.toObject();
        m.setupAsset.url = setupObj.value(QLatin1String("url")).toString().toStdString();
        m.setupAsset.sha256 = setupObj.value(QLatin1String("sha256")).toString().toStdString();
        const QJsonValue size = setupObj.value(QLatin1String("size"));
        m.setupAsset.size = size.isDouble() ? static_cast<std::int64_t>(size.toDouble()) : -1;
    }

    if (const auto err = validateUpdateManifest(m, hasSetup)) { return *err; }
    return m;
}

} // namespace dish::update
