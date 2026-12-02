#pragma once
#include "mylo/ui_backend.hpp"
#include <memory>
#include <string>
namespace mylo {
std::unique_ptr<UiBackend> create_backend(const std::string& root,const std::string& source_jpeg);
}
