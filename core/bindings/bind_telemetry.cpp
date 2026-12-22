// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/telemetry.hpp"
#include "kshar/types.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <nanobind/nanobind.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/vector.h>
#include <new>
#include <optional>
#include <vector>

namespace nb = nanobind;

namespace kshar::bindings {

namespace {

using kshar::telemetry::EventKind;
using kshar::telemetry::HdrHistogram;
using kshar::telemetry::HdrHistogramConfig;
using kshar::telemetry::HdrSummary;
using kshar::telemetry::MpscRingBuffer;
using kshar::telemetry::SpscRingBuffer;
using kshar::telemetry::TelemetryEvent;

void init_telemetry_event(TelemetryEvent* self, std::uint64_t timestamp_ns, std::uint64_t run_id,
                          std::uint64_t op_id, std::uint64_t payload_u64, double metric_value,
                          std::uint32_t worker_id, std::uint32_t target_id, std::uint32_t flags,
                          EventKind kind, std::uint8_t status, std::uint64_t seq) noexcept {
    new (self) TelemetryEvent{
        .timestamp_ns = timestamp_ns,
        .run_id = run_id,
        .op_id = op_id,
        .payload_u64 = payload_u64,
        .metric_value = metric_value,
        .worker_id = worker_id,
        .target_id = target_id,
        .flags = flags,
        .kind = kind,
        .status = status,
        .reserved = 0U,
        .seq = seq,
    };
}

void init_hdr_config(HdrHistogramConfig* self, std::uint64_t lowest_discernible_value,
                     std::uint64_t highest_trackable_value, std::uint8_t significant_digits) noexcept {
    new (self) HdrHistogramConfig{
        .lowest_discernible_value = lowest_discernible_value,
        .highest_trackable_value = highest_trackable_value,
        .significant_digits = significant_digits,
    };
}

// Wrap over-aligned (64-byte) ring buffers behind aligned heap allocation so CPython's
// PyObject storage never sees sub-64B misaligned members under UBSan.
template <typename RingT>
class PyRingBuffer {
public:
    explicit PyRingBuffer(std::size_t capacity = 4096U)
        : inner_(std::make_unique<RingT>(capacity)) {}

    [[nodiscard]] bool is_valid() const noexcept {
        return inner_->is_valid();
    }
    [[nodiscard]] std::size_t capacity() const noexcept {
        return inner_->capacity();
    }
    [[nodiscard]] std::size_t approximate_size() const noexcept {
        return inner_->approximate_size();
    }
    [[nodiscard]] bool empty() const noexcept {
        return inner_->empty();
    }
    [[nodiscard]] std::uint64_t dropped_count() const noexcept {
        return inner_->dropped_count();
    }
    [[nodiscard]] bool try_push(const TelemetryEvent& event) noexcept {
        return inner_->try_push(event);
    }
    [[nodiscard]] std::size_t try_push_batch(const std::vector<TelemetryEvent>& events) noexcept {
        return inner_->try_push_batch(events.data(), events.size());
    }
    [[nodiscard]] std::optional<TelemetryEvent> try_pop() noexcept {
        TelemetryEvent ev{};
        if (!inner_->try_pop(ev)) {
            return std::nullopt;
        }
        return ev;
    }
    [[nodiscard]] std::vector<TelemetryEvent> try_pop_batch(std::size_t max_count) {
        std::vector<TelemetryEvent> out(max_count);
        const std::size_t n = inner_->try_pop_batch(out.data(), out.size());
        out.resize(n);
        return out;
    }

private:
    std::unique_ptr<RingT> inner_;
};

using PySpscRingBuffer = PyRingBuffer<SpscRingBuffer>;
using PyMpscRingBuffer = PyRingBuffer<MpscRingBuffer>;

std::size_t hdr_record_batch_py(HdrHistogram& self, const std::vector<std::uint64_t>& values) noexcept {
    std::size_t accepted = 0U;
    for (const std::uint64_t val : values) {
        if (self.record(val, 1U)) {
            ++accepted;
        }
    }
    return accepted;
}

} // namespace

void register_telemetry(nb::module_& module);

void register_telemetry(nb::module_& module) {
    nb::enum_<EventKind>(module, "EventKind")
        .value("INVALID", EventKind::Invalid)
        .value("FAULT_INJECTED", EventKind::FaultInjected)
        .value("STRESS_SAMPLE", EventKind::StressSample)
        .value("LATENCY_SAMPLE", EventKind::LatencySample)
        .value("METRIC_SNAPSHOT", EventKind::MetricSnapshot)
        .value("WATCHDOG_ALERT", EventKind::WatchdogAlert)
        .value("CAMPAIGN_MARKER", EventKind::CampaignMarker)
        .value("ANOMALY_DETECTED", EventKind::AnomalyDetected);

    nb::class_<TelemetryEvent>(module, "TelemetryEvent")
        .def("__init__", &init_telemetry_event, nb::arg("timestamp_ns") = 0ULL,
             nb::arg("run_id") = 0ULL, nb::arg("op_id") = 0ULL, nb::arg("payload_u64") = 0ULL,
             nb::arg("metric_value") = 0.0, nb::arg("worker_id") = 0U, nb::arg("target_id") = 0U,
             nb::arg("flags") = 0U, nb::arg("kind") = EventKind::Invalid, nb::arg("status") = 0U,
             nb::arg("seq") = 0ULL)
        .def_rw("timestamp_ns", &TelemetryEvent::timestamp_ns)
        .def_rw("run_id", &TelemetryEvent::run_id)
        .def_rw("op_id", &TelemetryEvent::op_id)
        .def_rw("payload_u64", &TelemetryEvent::payload_u64)
        .def_rw("metric_value", &TelemetryEvent::metric_value)
        .def_rw("worker_id", &TelemetryEvent::worker_id)
        .def_rw("target_id", &TelemetryEvent::target_id)
        .def_rw("flags", &TelemetryEvent::flags)
        .def_rw("kind", &TelemetryEvent::kind)
        .def_rw("status", &TelemetryEvent::status)
        .def_rw("reserved", &TelemetryEvent::reserved)
        .def_rw("seq", &TelemetryEvent::seq);

    nb::class_<PySpscRingBuffer>(module, "SpscRingBuffer")
        .def(nb::init<std::size_t>(), nb::arg("capacity") = 4096U)
        .def("is_valid", &PySpscRingBuffer::is_valid)
        .def("capacity", &PySpscRingBuffer::capacity)
        .def("approximate_size", &PySpscRingBuffer::approximate_size)
        .def("empty", &PySpscRingBuffer::empty)
        .def("dropped_count", &PySpscRingBuffer::dropped_count)
        .def("try_push", &PySpscRingBuffer::try_push, nb::arg("event"))
        .def("try_push_batch", &PySpscRingBuffer::try_push_batch, nb::arg("events"),
             nb::call_guard<nb::gil_scoped_release>())
        .def("try_pop", &PySpscRingBuffer::try_pop)
        .def("try_pop_batch", &PySpscRingBuffer::try_pop_batch, nb::arg("max_count"),
             nb::call_guard<nb::gil_scoped_release>());

    nb::class_<PyMpscRingBuffer>(module, "MpscRingBuffer")
        .def(nb::init<std::size_t>(), nb::arg("capacity") = 4096U)
        .def("is_valid", &PyMpscRingBuffer::is_valid)
        .def("capacity", &PyMpscRingBuffer::capacity)
        .def("approximate_size", &PyMpscRingBuffer::approximate_size)
        .def("empty", &PyMpscRingBuffer::empty)
        .def("dropped_count", &PyMpscRingBuffer::dropped_count)
        .def("try_push", &PyMpscRingBuffer::try_push, nb::arg("event"))
        .def("try_push_batch", &PyMpscRingBuffer::try_push_batch, nb::arg("events"),
             nb::call_guard<nb::gil_scoped_release>())
        .def("try_pop", &PyMpscRingBuffer::try_pop)
        .def("try_pop_batch", &PyMpscRingBuffer::try_pop_batch, nb::arg("max_count"),
             nb::call_guard<nb::gil_scoped_release>());

    nb::class_<HdrHistogramConfig>(module, "HdrHistogramConfig")
        .def("__init__", &init_hdr_config, nb::arg("lowest_discernible_value") = 1ULL,
             nb::arg("highest_trackable_value") = 60'000'000'000ULL,
             nb::arg("significant_digits") = 3U)
        .def_rw("lowest_discernible_value", &HdrHistogramConfig::lowest_discernible_value)
        .def_rw("highest_trackable_value", &HdrHistogramConfig::highest_trackable_value)
        .def_rw("significant_digits", &HdrHistogramConfig::significant_digits);

    nb::class_<HdrSummary>(module, "HdrSummary")
        .def(nb::init<>())
        .def_ro("total_count", &HdrSummary::total_count)
        .def_ro("min_value", &HdrSummary::min_value)
        .def_ro("max_value", &HdrSummary::max_value)
        .def_ro("mean", &HdrSummary::mean)
        .def_ro("stddev", &HdrSummary::stddev)
        .def_ro("p50", &HdrSummary::p50)
        .def_ro("p95", &HdrSummary::p95)
        .def_ro("p99", &HdrSummary::p99)
        .def_ro("p99_9", &HdrSummary::p99_9)
        .def_ro("p99_99", &HdrSummary::p99_99);

    nb::class_<HdrHistogram>(module, "HdrHistogram")
        .def(nb::init<HdrHistogramConfig>(), nb::arg("config") = HdrHistogramConfig{})
        .def("is_valid", &HdrHistogram::is_valid)
        .def("record", &HdrHistogram::record, nb::arg("value"), nb::arg("count") = 1ULL)
        .def("record_corrected", &HdrHistogram::record_corrected, nb::arg("value"),
             nb::arg("expected_interval"))
        .def("record_batch", &hdr_record_batch_py, nb::arg("values"),
             nb::call_guard<nb::gil_scoped_release>())
        .def("reset", &HdrHistogram::reset)
        .def("value_at_percentile", &HdrHistogram::value_at_percentile, nb::arg("percentile"))
        .def("summarize", &HdrHistogram::summarize)
        .def("merge", &HdrHistogram::merge, nb::arg("other"))
        .def("bucket_count", &HdrHistogram::bucket_count)
        .def("total_count", &HdrHistogram::total_count)
        .def("min_value", &HdrHistogram::min_value)
        .def("max_value", &HdrHistogram::max_value)
        .def("config", &HdrHistogram::config);
}

} // namespace kshar::bindings
