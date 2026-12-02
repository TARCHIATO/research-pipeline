#pragma once

#include "klsv/AlignedAllocator.hpp"

#include <cstddef>

namespace klsv {

/** Three-point finite-difference coefficients at one grid node. */
struct ThreePointWeights {
    double lower{};  ///< Coefficient of node i-1.
    double center{}; ///< Coefficient of node i.
    double upper{};  ///< Coefficient of node i+1.
};

/** One non-uniform sinh axis with one exact anchor, including the zero boundary. */
class AxisGrid {
  public:
    /** Builds a monotone sinh axis on [0,upper_bound] with an exact anchor. */
    AxisGrid(std::size_t node_count, double anchor, double upper_bound);

    /** Returns the number of nodes. */
    [[nodiscard]] std::size_t size() const noexcept {
        return nodes_.size();
    }
    /** Returns the exact anchor index. */
    [[nodiscard]] std::size_t anchor_index() const noexcept {
        return anchor_index_;
    }
    /** Returns one node without bounds checking. */
    [[nodiscard]] double operator[](std::size_t index) const noexcept {
        return nodes_[index];
    }
    /** Returns all aligned node coordinates. */
    [[nodiscard]] const AlignedVector<double>& nodes() const noexcept {
        return nodes_;
    }
    /** Returns first-derivative weights at an interior node. */
    [[nodiscard]] const ThreePointWeights& first(std::size_t index) const noexcept {
        return first_[index];
    }
    /** Returns second-derivative weights at an interior node. */
    [[nodiscard]] const ThreePointWeights& second(std::size_t index) const noexcept {
        return second_[index];
    }

  private:
    AlignedVector<double> nodes_;
    AlignedVector<ThreePointWeights> first_;
    AlignedVector<ThreePointWeights> second_;
    std::size_t anchor_index_{};

    void build_nodes(double anchor, double upper_bound);
    void build_weights();
};

/** Row-major two-dimensional grid and one aligned scalar field. */
class Grid2D {
  public:
    /** Builds spot and variance axes plus one aligned row-major scalar field. */
    Grid2D(std::size_t s_nodes, std::size_t v_nodes, double strike, double s_max,
           double initial_variance, double v_max);

    /** Returns the spot-axis size. */
    [[nodiscard]] std::size_t s_size() const noexcept {
        return s_axis_.size();
    }
    /** Returns the variance-axis size. */
    [[nodiscard]] std::size_t v_size() const noexcept {
        return v_axis_.size();
    }
    /** Returns the flattened field size. */
    [[nodiscard]] std::size_t size() const noexcept {
        return values_.size();
    }
    /** Converts (spot,variance) coordinates to a row-major offset. */
    [[nodiscard]] std::size_t index(std::size_t i, std::size_t j) const noexcept {
        return i * v_size() + j;
    }

    /** Returns a mutable field value without bounds checking. */
    [[nodiscard]] double& operator()(std::size_t i, std::size_t j) noexcept {
        return values_[index(i, j)];
    }
    /** Returns a field value without bounds checking. */
    [[nodiscard]] double operator()(std::size_t i, std::size_t j) const noexcept {
        return values_[index(i, j)];
    }

    /** Returns the spot axis. */
    [[nodiscard]] const AxisGrid& s_axis() const noexcept {
        return s_axis_;
    }
    /** Returns the variance axis. */
    [[nodiscard]] const AxisGrid& v_axis() const noexcept {
        return v_axis_;
    }
    /** Returns the mutable aligned field storage. */
    [[nodiscard]] AlignedVector<double>& values() noexcept {
        return values_;
    }
    /** Returns the aligned field storage. */
    [[nodiscard]] const AlignedVector<double>& values() const noexcept {
        return values_;
    }

  private:
    AxisGrid s_axis_;
    AxisGrid v_axis_;
    AlignedVector<double> values_;
};

} // namespace klsv
