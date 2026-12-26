#include "graphics/DockBackBuffer.h"
#include "settings/Config.h"
#include <filesystem>
#include <string>

int main() {
    namespace fs = std::filesystem;
    DockBackBuffer buffer;
    if (buffer.ensure(0, 0) || !buffer.ensure(32, 32)) return 1;
    const auto bitmap = buffer.bitmap;
    if (!buffer.ensure(32, 32) || bitmap != buffer.bitmap) return 2;
    if (!buffer.ensure(160, 48) || !buffer.pixels || buffer.width != 160) return 3;
    buffer.reset();
    buffer.reset();
    if (buffer.bitmap || buffer.pixels || buffer.memoryDc || buffer.screenDc) return 4;
    if (!buffer.ensure(16, 16)) return 5;

    const auto dir = fs::temp_directory_path() /
        (L"GraphiteDock-test-" + std::to_wstring(GetCurrentProcessId()));
    if (!fs::create_directory(dir)) return 6;
    struct Cleanup {
        fs::path directory;
        ~Cleanup() { std::error_code ec; fs::remove_all(directory, ec); }
    } cleanup{dir};
    const auto file = dir / L"настройки.txt";
    if (!WriteSettingsFileAtomically(file, "old")) return 7;
    if (!WriteSettingsFileAtomically(file, "\xEF\xBB\xBF" + WideToUtf8(L"Музыка\r\nПуск\n"))) return 8;
    const auto lines = ReadUtf8Lines(file);
    if (lines.size() != 2 || lines[0] != L"Музыка" || lines[1] != L"Пуск") return 9;
    if (WriteSettingsFileAtomically(dir / L"missing" / L"test", "x")) return 10;
    return 0;
}
