// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/fault.hpp"
#include "kshar/types.hpp"

#include <Python.h>
#include <cstddef>
#include <cstdint>
#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <new>
#include <stdexcept>
#include <string_view>

namespace nb = nanobind;

namespace kshar::bindings {

namespace {

void init_bitflip_spec(kshar::fault::BitFlipSpec* self, kshar::fault::BitRegion region,
                       std::uint8_t explicit_bit_index, std::uint8_t bits_per_element,
                       double injection_rate, std::uint64_t target_count) noexcept {
    new (self) kshar::fault::BitFlipSpec{
        .region = region,
        .explicit_bit_index = explicit_bit_index,
        .bits_per_element = bits_per_element,
        .injection_rate = injection_rate,
        .target_count = target_count,
    };
}

bool map_pep3118_format(const char* raw_fmt, Py_ssize_t itemsize,
                        kshar::DType& out_dtype) noexcept {
    std::string_view fmt = (raw_fmt != nullptr) ? std::string_view(raw_fmt) : std::string_view("B");
    if (fmt.empty()) {
        return false;
    }

    if (fmt[0] == '@' || fmt[0] == '=' || fmt[0] == '<') {
        fmt.remove_prefix(1U);
    } else if (fmt[0] == '>' || fmt[0] == '!') {
        if (itemsize > 1) {
            return false;
        }
        fmt.remove_prefix(1U);
    }

    if (fmt.size() != 1U) {
        return false;
    }

    switch (fmt[0]) {
    case 'd':
        if (itemsize == 8) {
            out_dtype = kshar::DType::Float64;
            return true;
        }
        return false;
    case 'f':
        if (itemsize == 4) {
            out_dtype = kshar::DType::Float32;
            return true;
        }
        return false;
    case 'e':
        if (itemsize == 2) {
            out_dtype = kshar::DType::Float16;
            return true;
        }
        return false;
    case 'i':
    case 'l':
        if (itemsize == 4) {
            out_dtype = kshar::DType::Int32;
            return true;
        }
        return false;
    case 'h':
        if (itemsize == 2) {
            out_dtype = kshar::DType::Int16;
            return true;
        }
        return false;
    case 'b':
        if (itemsize == 1) {
            out_dtype = kshar::DType::Int8;
            return true;
        }
        return false;
    case 'B':
        if (itemsize == 1) {
            out_dtype = kshar::DType::UInt8;
            return true;
        }
        return false;
    default:
        return false;
    }
}

bool map_dlpack_dtype(nb::dlpack::dtype dt, kshar::DType& out_dtype) noexcept {
    if (dt.lanes != 1U) {
        return false;
    }
    const auto code = static_cast<nb::dlpack::dtype_code>(dt.code);
    if (code == nb::dlpack::dtype_code::Float) {
        if (dt.bits == 64U) {
            out_dtype = kshar::DType::Float64;
            return true;
        }
        if (dt.bits == 32U) {
            out_dtype = kshar::DType::Float32;
            return true;
        }
        if (dt.bits == 16U) {
            out_dtype = kshar::DType::Float16;
            return true;
        }
        return false;
    }
    if (code == nb::dlpack::dtype_code::Bfloat && dt.bits == 16U) {
        out_dtype = kshar::DType::BFloat16;
        return true;
    }
    if (code == nb::dlpack::dtype_code::Int) {
        if (dt.bits == 32U) {
            out_dtype = kshar::DType::Int32;
            return true;
        }
        if (dt.bits == 16U) {
            out_dtype = kshar::DType::Int16;
            return true;
        }
        if (dt.bits == 8U) {
            out_dtype = kshar::DType::Int8;
            return true;
        }
        return false;
    }
    if (code == nb::dlpack::dtype_code::UInt && dt.bits == 8U) {
        out_dtype = kshar::DType::UInt8;
        return true;
    }
    return false;
}

class PyBufferGuard {
public:
    PyBufferGuard() = default;
    ~PyBufferGuard() {
        if (active_) {
            PyBuffer_Release(&view_);
        }
    }

    PyBufferGuard(const PyBufferGuard&) = delete;
    PyBufferGuard& operator=(const PyBufferGuard&) = delete;
    PyBufferGuard(PyBufferGuard&&) = delete;
    PyBufferGuard& operator=(PyBufferGuard&&) = delete;

    [[nodiscard]] bool acquire(PyObject* obj) noexcept {
        if (PyObject_GetBuffer(obj, &view_, PyBUF_FULL_RO) != 0) {
            PyErr_Clear();
            return false;
        }
        active_ = true;
        return true;
    }

    [[nodiscard]] const Py_buffer& get() const noexcept {
        return view_;
    }

private:
    Py_buffer view_{};
    bool active_ = false;
};

kshar::StatusCode build_view_from_pybuffer(const Py_buffer& py_buf,
                                           kshar::TensorView& out_view) noexcept {
    if (py_buf.buf == nullptr || py_buf.suboffsets != nullptr) {
        return kshar::StatusCode::InvalidStride;
    }
    if (py_buf.ndim < 0 || static_cast<std::size_t>(py_buf.ndim) > kshar::kMaxTensorDims) {
        return kshar::StatusCode::InvalidArgument;
    }
    kshar::DType dtype = kshar::DType::Float32;
    if (!map_pep3118_format(py_buf.format, py_buf.itemsize, dtype)) {
        return kshar::StatusCode::UnsupportedDType;
    }

    out_view = kshar::TensorView{};
    out_view.data = py_buf.buf;
    out_view.dtype = dtype;
    out_view.ndim = static_cast<std::uint8_t>(py_buf.ndim);
    out_view.writable = (py_buf.readonly == 0);

    for (int i = 0; i < py_buf.ndim; ++i) {
        const std::size_t dim = static_cast<std::size_t>(i);
        out_view.shape[dim] = static_cast<std::int64_t>(py_buf.shape[i]);
        const Py_ssize_t raw_stride =
            (py_buf.strides != nullptr) ? py_buf.strides[i] : py_buf.itemsize;
        out_view.byte_strides[dim] = static_cast<std::int64_t>(raw_stride);
    }
    return kshar::StatusCode::Ok;
}

kshar::StatusCode build_view_from_ndarray(const nb::ndarray<nb::device::cpu>& arr,
                                          kshar::TensorView& out_view) noexcept {
    if (arr.data() == nullptr || arr.ndim() > kshar::kMaxTensorDims) {
        return kshar::StatusCode::InvalidArgument;
    }
    kshar::DType dtype = kshar::DType::Float32;
    if (!map_dlpack_dtype(arr.dtype(), dtype)) {
        return kshar::StatusCode::UnsupportedDType;
    }

    out_view = kshar::TensorView{};
    out_view.data = arr.data();
    out_view.dtype = dtype;
    out_view.ndim = static_cast<std::uint8_t>(arr.ndim());
    out_view.writable = true;

    const std::size_t elem_bytes = kshar::dtype_size_bytes(dtype);
    for (std::size_t i = 0U; i < arr.ndim(); ++i) {
        out_view.shape[i] = static_cast<std::int64_t>(arr.shape(i));
        out_view.byte_strides[i] = arr.stride(i) * static_cast<std::int64_t>(elem_bytes);
    }
    return kshar::StatusCode::Ok;
}

} // namespace

kshar::StatusCode tensor_view_from_ndarray_py(const nb::ndarray<nb::device::cpu>& arr,
                                               kshar::TensorView& out_view) noexcept {
    return build_view_from_ndarray(arr, out_view);
}

namespace {

std::uint64_t resolve_bit_mask_py(kshar::DType dtype, const kshar::fault::BitFlipSpec& spec,
                                  kshar::DeterministicRng& rng) {
    std::uint64_t mask = 0ULL;
    const kshar::StatusCode rc = kshar::fault::resolve_bit_mask(dtype, spec, rng, mask);
    if (rc != kshar::StatusCode::Ok) {
        throw std::invalid_argument(kshar::status_message(rc));
    }
    return mask;
}

kshar::fault::FaultReport inject_tensor_bitflips_py(nb::handle tensor_obj,
                                                    const kshar::fault::BitFlipSpec& spec,
                                                    kshar::DeterministicRng& rng) {
    kshar::fault::FaultReport report{};
    kshar::TensorView view{};

    PyBufferGuard py_buf;
    if (PyObject_CheckBuffer(tensor_obj.ptr()) != 0 && py_buf.acquire(tensor_obj.ptr())) {
        const kshar::StatusCode rc = build_view_from_pybuffer(py_buf.get(), view);
        if (rc != kshar::StatusCode::Ok) {
            report.status = rc;
            return report;
        }
        static_cast<void>(kshar::fault::inject_tensor_bitflips(view, spec, rng, report));
        return report;
    }

    if (nb::isinstance<nb::ndarray<nb::device::cpu>>(tensor_obj)) {
        auto arr = nb::cast<nb::ndarray<nb::device::cpu>>(tensor_obj);
        const kshar::StatusCode rc = build_view_from_ndarray(arr, view);
        if (rc != kshar::StatusCode::Ok) {
            report.status = rc;
            return report;
        }
        static_cast<void>(kshar::fault::inject_tensor_bitflips(view, spec, rng, report));
        return report;
    }

    report.status = kshar::StatusCode::InvalidArgument;
    return report;
}

} // namespace

void register_fault(nb::module_& module);

void register_fault(nb::module_& module) {
    nb::enum_<kshar::fault::BitRegion>(module, "BitRegion")
        .value("ANY", kshar::fault::BitRegion::Any)
        .value("SIGN", kshar::fault::BitRegion::Sign)
        .value("EXPONENT", kshar::fault::BitRegion::Exponent)
        .value("MANTISSA", kshar::fault::BitRegion::Mantissa)
        .value("EXPONENT_MSB", kshar::fault::BitRegion::ExponentMsb)
        .value("MANTISSA_MSB", kshar::fault::BitRegion::MantissaMsb)
        .value("EXPLICIT_BIT", kshar::fault::BitRegion::ExplicitBit);

    nb::enum_<kshar::fault::FaultKind>(module, "FaultKind")
        .value("BIT_FLIP", kshar::fault::FaultKind::BitFlip)
        .value("STUCK_AT_ZERO", kshar::fault::FaultKind::StuckAtZero)
        .value("STUCK_AT_ONE", kshar::fault::FaultKind::StuckAtOne)
        .value("BURST", kshar::fault::FaultKind::Burst)
        .value("PRECISION_DECAY", kshar::fault::FaultKind::PrecisionDecay)
        .value("NAN_CASCADE", kshar::fault::FaultKind::NanCascade)
        .value("SUBNORMAL_STORM", kshar::fault::FaultKind::SubnormalStorm)
        .value("BIT_ROT", kshar::fault::FaultKind::BitRot)
        .value("REDUCTION_SCRAMBLE", kshar::fault::FaultKind::ReductionScramble);

    nb::enum_<kshar::fault::RoundingMode>(module, "RoundingMode")
        .value("NEAREST_EVEN", kshar::fault::RoundingMode::NearestEven)
        .value("TRUNCATE_ZERO", kshar::fault::RoundingMode::TruncateZero)
        .value("STOCHASTIC", kshar::fault::RoundingMode::Stochastic);

    nb::class_<kshar::fault::BitFlipSpec>(module, "BitFlipSpec")
        .def("__init__", &init_bitflip_spec, nb::arg("region") = kshar::fault::BitRegion::Any,
             nb::arg("explicit_bit_index") = 0U, nb::arg("bits_per_element") = 1U,
             nb::arg("injection_rate") = 0.0, nb::arg("target_count") = 0ULL)
        .def_rw("region", &kshar::fault::BitFlipSpec::region)
        .def_rw("explicit_bit_index", &kshar::fault::BitFlipSpec::explicit_bit_index)
        .def_rw("bits_per_element", &kshar::fault::BitFlipSpec::bits_per_element)
        .def_rw("injection_rate", &kshar::fault::BitFlipSpec::injection_rate)
        .def_rw("target_count", &kshar::fault::BitFlipSpec::target_count);

    nb::class_<kshar::fault::FaultReport>(module, "FaultReport")
        .def(nb::init<>())
        .def_ro("status", &kshar::fault::FaultReport::status)
        .def_ro("total_elements", &kshar::fault::FaultReport::total_elements)
        .def_ro("elements_mutated", &kshar::fault::FaultReport::elements_mutated)
        .def_ro("bits_flipped", &kshar::fault::FaultReport::bits_flipped)
        .def_ro("nan_inf_induced", &kshar::fault::FaultReport::nan_inf_induced)
        .def_ro("subnormals_induced", &kshar::fault::FaultReport::subnormals_induced)
        .def_ro("elapsed_ns", &kshar::fault::FaultReport::elapsed_ns);

    module.def("is_bits_nan_or_inf", &kshar::fault::is_bits_nan_or_inf, nb::arg("raw_bits"),
               nb::arg("dtype"), "Check if raw bit pattern encodes NaN or Inf for dtype.");
    module.def("is_bits_subnormal", &kshar::fault::is_bits_subnormal, nb::arg("raw_bits"),
               nb::arg("dtype"), "Check if raw bit pattern encodes a subnormal number for dtype.");
    module.def("resolve_bit_mask", &resolve_bit_mask_py, nb::arg("dtype"), nb::arg("spec"),
               nb::arg("rng"), "Sample a deterministic XOR bit-mask for dtype and BitFlipSpec.");
    module.def("inject_tensor_bitflips", &inject_tensor_bitflips_py, nb::arg("tensor"),
               nb::arg("spec"), nb::arg("rng"),
               "Inject zero-copy IEEE-754 or integer bit-flips directly into host tensor memory.");
}

} // namespace kshar::bindings
