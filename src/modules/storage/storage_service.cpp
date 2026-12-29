#include "storage_service.h"
#include <SD.h>
#include <SPI.h>
#include <cstring>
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

bool storage_append(const char* path, const char* data) {
    if (!path || !data) return false;
    return storage_write_bytes(path, (const uint8_t*)data, strlen(data), true);
}

static bool storage_delete_recursive(const char* path) {
    if (!path || !*path || strcmp(path, "/") == 0) return false;

    File entry = SD.open(path);
    if (!entry) return false;

    if (entry.isDirectory()) {
        for (File child = entry.openNextFile(); child; child = entry.openNextFile()) {
            std::string childPath = child.name();
            bool isDirectory = child.isDirectory();
            child.close();

            if (childPath.empty()) {
                entry.close();
                return false;
            }
            if (childPath.find('/') == std::string::npos) {
                std::string dirPath(path);
                while (dirPath.size() > 1 && dirPath.back() == '/') dirPath.pop_back();
                childPath = dirPath + "/" + childPath;
            }

            if (!storage_delete_recursive(childPath.c_str())) {
                entry.close();
                return false;
            }
        }
    }

    entry.close();
    return SD.remove(path);
}

bool storage_delete(const char* path) {
    if (!path || !*path) return false;
    SpiBusGuard bus;
    if (!SD.exists(path)) return false;
    return storage_delete_recursive(path);
}

bool storage_remove(const char* path) {
    return storage_delete(path);
}

bool storage_is_dir(const char* path) {
    SpiBusGuard bus;
    if (!path || !*path || !SD.exists(path)) return false;
    File entry = SD.open(path);
    if (!entry) return false;
    bool is_directory = entry.isDirectory();
    entry.close();
    return is_directory;
}

bool storage_mkdir(const char* path) {
    if (!path || !*path) return false;
    SpiBusGuard bus;
    return storage_ensure_dir(path);
}

static bool storage_copy_recursive(const char* src, const char* dst) {
    if (!src || !dst || strcmp(src, "/") == 0 || SD.exists(dst)) return false;

    File source = SD.open(src);
    if (!source) return false;

    if (!source.isDirectory()) {
        File destination = SD.open(dst, FILE_WRITE);
        if (!destination) {
            source.close();
            return false;
        }

        uint8_t buffer[512];
        bool ok = true;
        while (ok) {
            size_t count = source.read(buffer, sizeof(buffer));
            if (count == 0) break;
            if (destination.write(buffer, count) != count) ok = false;
        }
        destination.close();
        source.close();
        return ok;
    }

    source.close();
    if (!SD.mkdir(dst)) return false;

    source = SD.open(src);
    if (!source) return false;
    for (File child = source.openNextFile(); child; child = source.openNextFile()) {
        std::string childName = child.name();
        child.close();
        if (childName.empty()) {
            source.close();
            return false;
        }
        if (childName.find('/') == std::string::npos) {
            std::string srcBase(src);
            while (srcBase.size() > 1 && srcBase.back() == '/') srcBase.pop_back();
            childName = srcBase + "/" + childName;
        }

        std::string dstBase(dst);
        while (dstBase.size() > 1 && dstBase.back() == '/') dstBase.pop_back();
        size_t slash = childName.find_last_of('/');
        std::string dstChild = dstBase + "/" + (slash == std::string::npos ? childName : childName.substr(slash + 1));
        if (!storage_copy_recursive(childName.c_str(), dstChild.c_str())) {
            source.close();
            return false;
        }
    }
    source.close();
    return true;
}

bool storage_copy(const char* src, const char* dst) {
    if (!src || !dst || !*src || !*dst || strcmp(src, "/") == 0) return false;
    SpiBusGuard bus;
    if (!SD.exists(src) || SD.exists(dst)) return false;

    std::string dstStr(dst);
    while (dstStr.size() > 1 && dstStr.back() == '/') dstStr.pop_back();
    std::string srcStr(src);
    while (srcStr.size() > 1 && srcStr.back() == '/') srcStr.pop_back();
    if (dstStr == srcStr || dstStr.find(srcStr + "/") == 0) return false;
    size_t slash = dstStr.find_last_of('/');
    if (slash != std::string::npos && slash > 0) {
        std::string parent = dstStr.substr(0, slash);
        if (!storage_ensure_dir(parent.c_str())) return false;
    }
    return storage_copy_recursive(src, dstStr.c_str());
}

bool storage_move(const char* src, const char* dst) {
    if (!src || !dst || !*src || !*dst || strcmp(src, "/") == 0) return false;
    SpiBusGuard bus;
    if (!SD.exists(src) || SD.exists(dst)) return false;

    std::string dstStr(dst);
    while (dstStr.size() > 1 && dstStr.back() == '/') dstStr.pop_back();
    std::string srcStr(src);
    while (srcStr.size() > 1 && srcStr.back() == '/') srcStr.pop_back();
    if (dstStr == srcStr || dstStr.find(srcStr + "/") == 0) return false;
    size_t slash = dstStr.find_last_of('/');
    if (slash != std::string::npos && slash > 0) {
        std::string parent = dstStr.substr(0, slash);
        if (!storage_ensure_dir(parent.c_str())) return false;
    }

    if (SD.rename(src, dstStr.c_str())) return true;
    if (!storage_copy_recursive(src, dstStr.c_str())) return false;
    return storage_delete_recursive(src);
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

std::vector<std::string> storage_list(const char* dir) {
    std::vector<std::string> results;
    for (const DirEntry& entry : storage_list_dir_entries(dir)) {
        results.push_back(entry.name);
    }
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