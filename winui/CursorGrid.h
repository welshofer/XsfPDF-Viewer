#pragma once
#include "CursorGrid.g.h"

namespace winrt::XsfPDF::implementation {
struct CursorGrid : CursorGridT<CursorGrid> {
    CursorGrid();
    void SetCursorShape(int32_t shape);
private:
    int32_t shape_ = -1;
};
}
namespace winrt::XsfPDF::factory_implementation {
struct CursorGrid : CursorGridT<CursorGrid, implementation::CursorGrid> {};
}
