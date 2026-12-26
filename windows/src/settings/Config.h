#pragma once
#include <filesystem>
#include <string>
#include <vector>
std::wstring Utf8ToWide(const std::string& value);
std::string WideToUtf8(const std::wstring& value);
std::vector<std::wstring> ReadUtf8Lines(const std::filesystem::path& file);
bool WriteSettingsFileAtomically(const std::filesystem::path& destination, const std::string& content);
void InitializeConfig(std::filesystem::path&, std::filesystem::path&, std::filesystem::path&);
