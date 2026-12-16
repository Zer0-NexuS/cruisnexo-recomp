#pragma once
#include <filesystem>
class tms320c3x_device;
namespace native_opcodes {
 void initialize(tms320c3x_device&,const std::filesystem::path& cache);
 void finish(tms320c3x_device&,const std::filesystem::path& report);
}
