#include "pch.h"
#include "CursorGrid.h"
#include "CursorGrid.g.cpp"

namespace winrt::XsfPDF::implementation {
CursorGrid::CursorGrid() {
    SetCursorShape(0);
}
void CursorGrid::SetCursorShape(int32_t shape) {
    if (shape_ == shape) return;
    shape_ = shape;
    using Shape = Microsoft::UI::Input::InputSystemCursorShape;
    Shape target = Shape::Arrow;
    switch (shape) {
    case 1: target = Shape::Hand; break;
    case 2: target = Shape::IBeam; break;
    case 3: target = Shape::SizeAll; break;
    default: target = Shape::Arrow; break;
    }
    ProtectedCursor(Microsoft::UI::Input::InputSystemCursor::Create(target));
}
}
