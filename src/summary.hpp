// SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace logx {

/// Count, range, mean and percentiles of numbers, in little memory however many there
/// are. Percentiles are at most 1% off: values are counted in buckets that grow by 2%.
class Summary {
public:
    void add(double value) {
        ++count_;
        sum_ += value;
        min_ = std::min(min_, value);
        max_ = std::max(max_, value);
        if (std::fabs(value) < smallest) ++zeros_;
        else (value > 0 ? positive_ : negative_).add(bucket(std::fabs(value)), 1);
    }

    void merge(const Summary& other) {
        count_ += other.count_;
        sum_ += other.sum_;
        min_ = std::min(min_, other.min_);
        max_ = std::max(max_, other.max_);
        zeros_ += other.zeros_;
        positive_.merge(other.positive_);
        negative_.merge(other.negative_);
    }

    std::uint64_t count() const { return count_; }
    double min() const { return min_; }
    double max() const { return max_; }
    double mean() const { return sum_ / static_cast<double>(count_); }

    /// The value below which the given share of all values lies. Needs count() > 0.
    double percentile(double share) const {
        auto rank = static_cast<std::uint64_t>(share * static_cast<double>(count_ - 1));
        const auto value = [&]() -> double {
            for (std::size_t i = negative_.counts.size(); i-- > 0;) {
                if (rank < negative_.counts[i]) return -middle(negative_.first + int(i));
                rank -= negative_.counts[i];
            }
            if (rank < zeros_) return 0;
            rank -= zeros_;
            for (std::size_t i = 0; i < positive_.counts.size(); ++i) {
                if (rank < positive_.counts[i]) return middle(positive_.first + int(i));
                rank -= positive_.counts[i];
            }
            return max_;
        }();
        return std::clamp(value, min_, max_);
    }

private:
    static constexpr double smallest = 1e-9;
    static constexpr double growth = 1.02;

    static int bucket(double size) {
        static const double scale = 1 / std::log(growth);
        return static_cast<int>(std::ceil(std::log(size) * scale));
    }
    static double middle(int bucket) { return 2 * std::pow(growth, bucket) / (growth + 1); }

    struct Buckets {
        int first = 0;
        std::vector<std::uint64_t> counts;

        void add(int bucket, std::uint64_t count) {
            if (counts.empty()) first = bucket;
            if (bucket < first) {
                counts.insert(counts.begin(), static_cast<std::size_t>(first - bucket), 0);
                first = bucket;
            }
            const auto at = static_cast<std::size_t>(bucket - first);
            if (at >= counts.size()) counts.resize(at + 1);
            counts[at] += count;
        }
        void merge(const Buckets& other) {
            for (std::size_t i = 0; i < other.counts.size(); ++i) {
                if (other.counts[i] > 0) add(other.first + int(i), other.counts[i]);
            }
        }
    };

    std::uint64_t count_ = 0, zeros_ = 0;
    double sum_ = 0;
    double min_ = std::numeric_limits<double>::infinity();
    double max_ = -std::numeric_limits<double>::infinity();
    Buckets positive_, negative_;
};

}  // namespace logx
