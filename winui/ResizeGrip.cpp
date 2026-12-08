#include "pch.h"
#include "ResizeGrip.h"
#include "ResizeGrip.g.cpp"

namespace winrt::XsfPDF::implementation {
ResizeGrip::ResizeGrip() {
    ProtectedCursor(Microsoft::UI::Input::InputSystemCursor::Create(
        Microsoft::UI::Input::InputSystemCursorShape::SizeWestEast));
}
}
