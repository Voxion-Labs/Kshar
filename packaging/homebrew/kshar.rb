# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

class Kshar < Formula
  desc "ML numerical resilience, SDC, and hardware-stress experimentation lab"
  homepage "https://github.com/Voxion-Labs/Kshar"
  url "https://github.com/Voxion-Labs/Kshar/archive/refs/tags/v0.1.0.tar.gz"
  sha256 "0000000000000000000000000000000000000000000000000000000000000000"
  license :cannot_represent

  depends_on "cmake" => :build
  depends_on "ninja" => :build
  depends_on "python@3.12"

  def install
    system "cmake", "-S", ".", "-B", "build", "-G", "Ninja",
           *std_cmake_args,
           "-DKSHAR_WERROR=ON",
           "-DKSHAR_BUILD_TESTS=OFF",
           "-DKSHAR_BUILD_PYTHON=OFF",
           "-DKSHAR_ENABLE_INSTALL=ON"
    system "cmake", "--build", "build"
    system "cmake", "--install", "build"
    doc.install "LICENSE", "NOTICE"
  end

  test do
    assert_match "0.1.0", shell_output("#{bin}/kshar-cli --version")
  end
end
