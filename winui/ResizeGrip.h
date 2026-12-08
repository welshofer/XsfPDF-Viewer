#pragma once
#include "ResizeGrip.g.h"

namespace winrt::XsfPDF::implementation {
struct ResizeGrip : ResizeGripT<ResizeGrip> {
    ResizeGrip();
};
}
namespace winrt::XsfPDF::factory_implementation {
struct ResizeGrip : ResizeGripT<ResizeGrip, implementation::ResizeGrip> {};
}
