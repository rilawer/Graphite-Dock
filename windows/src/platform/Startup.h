#pragma once
#include <filesystem>
#include <string>
#include <vector>
std::wstring CurrentExecutablePath();
bool IsAutoStartEnabled();
bool IsAutoStartPathCurrent();
bool SetAutoStartEnabled(bool enabled);
