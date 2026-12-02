#pragma once

#include "module.hpp"
#include <neko/android.hpp>

neko::android::plt_slot<decltype(advance)> advance_slot{"counter", "advance"};
