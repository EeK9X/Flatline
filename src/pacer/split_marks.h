// Split screen's marks in motion clarity's picture (2.24): a line down the middle, and what each half shows.
// Without them the halves look the same whenever nothing moves, and split screen seemed broken.
// Pictures as Flatline's overlay hands them over: premultiplied BGRA, top row first.
#pragma once

#include <cstdint>
#include <vector>

namespace flatline::motion {

struct MarkPicture {
    int width = 0, height = 0;
    std::vector<uint32_t> pixels;
};

// Sizes follow the picture's height: text of 14 pixels at 720 rows, 42 at 4K.
MarkPicture SplitLine(int height);
// Both labels, the middle of the picture on the line. Empty when Windows can't draw the text.
MarkPicture SplitLabels(int height, const wchar_t* left, const wchar_t* right);
int SplitLabelsTop(int height, int labelsHeight);

} // namespace flatline::motion
