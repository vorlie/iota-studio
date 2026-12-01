// Copyright (C) 2026 Vorlie
// This file is part of Iota Studio.
//
// Iota Studio is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// Iota Studio is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
//
// See the LICENSE file for the full license text.
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "iota/model/scene.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace iota::engine {

enum class ShaderParamType {
  Float = 0,
  Vec2 = 1,
  Color = 2,
  Int = 3,
  Bool = 4,
};

struct ShaderParamSpec {
  std::string name;
  std::string label;
  ShaderParamType type = ShaderParamType::Float;
  float defVal[4] = {0.0f, 0.0f, 0.0f, 1.0f};
  float minVal = 0.0f;
  float maxVal = 1.0f;
  bool hasBounds = false;
};

[[nodiscard]] std::vector<ShaderParamSpec> parseShaderParamAnnotations(std::string_view glslSource);

bool syncShaderParamsToElementProps(iota::model::Element& el,
                                     const std::vector<ShaderParamSpec>& params);

}  // namespace iota::engine
