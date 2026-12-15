// SPDX-FileCopyrightText: Copyright 2026 EmuDEN contributors & FullDex contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <memory>
#include "runner.h"

namespace FullDexCore
{

std::unique_ptr<IRunner> CreateGbaRunner();

} // namespace FullDexCore
