// SPDX-FileCopyrightText: Copyright 2026 EmuDEN contributors & FullDex contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <memory>
#include "runner.h"

namespace FullDexCore
{

std::unique_ptr<IRunner> CreateDsRunner();

// Called from Host::SaveDirty (frontend/platform.cpp) when melonDS updates cartridge SRAM.
void NotifyDsSaveDirty(const uint8_t* data, uint32_t len);

} // namespace FullDexCore
