#include "storage_service.h"
#include <SD.h>
#include <SPI.h>
#include "../spi_bus/spi_bus.h"

bool storage_init() {
    SPI.begin(SD_SPI_SCK_PIN, SD_SPI_MISO_PIN, SD_SPI_MOSI_PIN, SD_SPI_CS_PIN);
    bool mounted = SD.begin(SD_SPI_CS_PIN, SPI, 25000000);
    Serial.printf("[STORAGE] SD.begin: %s\n", mounted ? "ok" : "failed");
    if (mounted) {
        Serial.printf("[STORAGE] card size: %llu bytes, root: %s\n",
                      (unsigned long long)SD.cardSize(), SD.exists("/") ? "ok" : "missing");
    }
    return mounted;
}

bool storage_is_ready() {
    SpiBusGuard bus;
    return SD.cardSize() > 0;
}

bool storage_wait_ready(unsigned long timeout_ms) {
    unsigned long start = millis();
    while (millis() - start < timeout_ms) {
        bool ready;
        {
            SpiBusGuard bus;   // scoped so the bus isn't held during the delays below
            ready = SD.cardSize() > 0 && SD.exists("/");
        }
        if (ready) {
            delay(50);  // Small delay to ensure filesystem is fully ready
            return true;
        }
        delay(10);
    }
    return false;
}

bool storage_exists(const char* path) {
    SpiBusGuard bus;
    return SD.exists(path);
}

bool storage_read(const char* path, char* buf, size_t maxlen) {
    SpiBusGuard bus;
    File f = SD.open(path, FILE_READ);
    if (!f) return false;

    size_t bytesRead = f.readBytes(buf, maxlen - 1);
    buf[bytesRead] = '\0';

    f.close();
    return true;
}

bool storage_ensure_dir(const char* path) {
    SpiBusGuard bus;   // recursive lock, storage_write() holds it already
    // Recursively create directories if they don't exist, INCLUDING the last component.
    // (The old loop only created everything up to the last '/', so "/a/b" created "/a"
    // but never "/a/b", and writes into a missing folder failed silently.)
    std::string pathStr(path);
    while (pathStr.size() > 1 && pathStr.back() == '/') pathStr.pop_back(); // ignore trailing slashes
    if (pathStr.empty() || pathStr == "/") return true; // nothing to create (root)

    size_t pos = 1;  // skip leading /
    while (true) {
        pos = pathStr.find('/', pos);
        std::string dir = (pos == std::string::npos) ? pathStr : pathStr.substr(0, pos);

        if (!SD.exists(dir.c_str())) {
            if (!SD.mkdir(dir.c_str())) {
                Serial.printf("[STORAGE] Failed to create directory: %s\n", dir.c_str());
                return false;
            }
        }

        if (pos == std::string::npos) break; // that was the full path
        pos++;
    }
    return true;
}

std::string storage_escape_lua_string(const std::string& input) {
    std::string output;
    for (char c : input) {
        switch (c) {
            case '\"': output += "\\\""; break;
            case '\\': output += "\\\\"; break;
            case '\n': output += "\\n"; break;
            case '\r': output += "\\r"; break;
            case '\t': output += "\\t"; break;
            default: output += c; break;
        }
    }
    return output;
}

bool storage_write(const char* path, const char* data) {
    SpiBusGuard bus;   // held for the whole write so a radio transfer can't land in the middle of it
    // Ensure parent directory exists
    std::string pathStr(path);
    size_t lastSlash = pathStr.find_last_of('/');
    if (lastSlash != std::string::npos) {
        std::string dir = pathStr.substr(0, lastSlash);
        if (!storage_ensure_dir(dir.c_str())) {
            Serial.printf("[STORAGE] Failed to ensure directory for: %s\n", path);
            return false;
        }
    }

    File f = SD.open(path, FILE_WRITE);
    if (!f) {
        Serial.printf("[STORAGE] Failed to open file for writing: %s\n", path);
        return false;
    }

    size_t written = f.print(data);
    f.close();
    
    if (written != strlen(data)) {
        Serial.printf("[STORAGE] Write incomplete for %s (wrote %zu/%zu bytes)\n", path, written, strlen(data));
        return false;
    }
    return true;
}

std::vector<std::string> storage_list_files(const char* dir, const char* extension) {
    SpiBusGuard bus;
    std::vector<std::string> results;

    File root = SD.open(dir);
    if (!root || !root.isDirectory()) {
        return results;
    }

    File file = root.openNextFile();
    while (file) {
        if (!file.isDirectory()) {
            std::string name = file.name();
            size_t extLen = strlen(extension);
            if (name.size() > extLen &&
                name.compare(name.size() - extLen, extLen, extension) == 0) {
                results.push_back(name);
            }
        }
            file.close();
            file = root.openNextFile();
    }
        root.close();

    return results;
}

std::vector<std::string> storage_list_dirs(const char* dir) {
    SpiBusGuard bus;
    std::vector<std::string> results;

    File root = SD.open(dir);
    if (!root || !root.isDirectory()) {
        return results;
    }

    File file = root.openNextFile();
    while (file) {
        if (file.isDirectory()) {
            results.push_back(file.name());
        }
            file.close();
            file = root.openNextFile();
    }
        root.close();

    return results;
}

std::vector<DirEntry> storage_list_dir_entries(const char* dir) {
    SpiBusGuard bus;
    std::vector<DirEntry> results;

    File root = SD.open(dir);
    if (!root || !root.isDirectory()) return results;

    File file = root.openNextFile();
    while (file) {
        results.push_back({file.name(), file.isDirectory()});
            file.close();
            file = root.openNextFile();
    }
        root.close();

    return results;
}

bool storage_write_bytes(const char* path, const uint8_t* data, size_t len, bool append) {
    SpiBusGuard bus;   // whole write under one lock, like storage_write()
    std::string pathStr(path);
    size_t lastSlash = pathStr.find_last_of('/');
    if (lastSlash != std::string::npos && lastSlash > 0) {
        std::string dir = pathStr.substr(0, lastSlash);
        if (!storage_ensure_dir(dir.c_str())) {
            Serial.printf("[STORAGE] Failed to ensure directory for: %s\n", path);
            return false;
        }
    }

    File f = SD.open(path, append ? FILE_APPEND : FILE_WRITE);
    if (!f) {
        Serial.printf("[STORAGE] Failed to open file for writing: %s\n", path);
        return false;
    }

    size_t written = len ? f.write(data, len) : 0;
    f.close();

    if (written != len) {
        Serial.printf("[STORAGE] Write incomplete for %s (wrote %zu/%zu bytes)\n", path, written, len);
        return false;
    }
    return true;
}

long storage_read_bytes(const char* path, size_t offset, uint8_t* buf, size_t len) {
    SpiBusGuard bus;
    File f = SD.open(path, FILE_READ);
    if (!f) return -1;
    if (f.isDirectory()) {
        f.close();
        return -1;
    }
    if (offset > 0 && !f.seek(offset)) {   // offset past the end: nothing to read
        f.close();
        return 0;
    }
    size_t n = f.read(buf, len);
    f.close();
    return (long)n;
}

size_t storage_get_file_size(const char* path) {
    SpiBusGuard bus;
    File f = SD.open(path, FILE_READ);
    if (!f) return 0;
    size_t size = f.size();
    f.close();
    return size;
}