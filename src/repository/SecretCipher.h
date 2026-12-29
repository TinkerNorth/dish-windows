// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The seam between a repository that stores a secret and the platform that
// protects it at rest. Abstract so the repositories can be pinned with a
// reversible fake and the stored shape inspected; DpapiSecretCipher (in
// src/source/system/) is the Windows implementation bound via
// makeDefaultSecretCipher() so repository/ never #includes source/.

#pragma once

#include <QByteArray>

#include <memory>
#include <optional>

namespace dish::source {

class SecretCipher {
  public:
    virtual ~SecretCipher() = default;

    virtual std::optional<QByteArray> protect(const QByteArray& plain) const = 0;
    virtual std::optional<QByteArray> unprotect(const QByteArray& blob) const = 0;
};

// Implemented in src/source/system/DpapiSecretCipher.cpp (dish_io) so
// repository/ depends only downward on this abstract port.
std::shared_ptr<SecretCipher> makeDefaultSecretCipher();

} // namespace dish::source
