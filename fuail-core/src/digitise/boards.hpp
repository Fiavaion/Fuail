// The printed ChArUco boards (ADR 0012). Board coordinates are OpenCV's: mm, y down, from the
// board's upper left corner.
#pragma once

#include <fuail/core/digitise.hpp>

#include <opencv2/objdetect/charuco_detector.hpp>
#include <vector>

namespace fuail::digitise {

struct Board {
    Sheet sheet{};
    pattern::Vec2 at; // its upper left corner on the page, y up
    cv::aruco::CharucoBoard board;

    [[nodiscard]] pattern::Vec2 size() const {
        const cv::Size squares = board.getChessboardSize();
        const auto side = static_cast<double>(board.getSquareLength());
        return {squares.width * side, squares.height * side};
    }
};

// Every board of every sheet.
[[nodiscard]] const std::vector<Board>& boards();

} // namespace fuail::digitise
