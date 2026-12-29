#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>
#include <string>

#define SD_SPI_SCK_PIN  40
#define SD_SPI_MISO_PIN 39
#define SD_SPI_MOSI_PIN 14
#define SD_SPI_CS_PIN   12

struct DirEntry {
    std::string name;
    bool is_dir;
};

bool storage_init();
bool storage_is_ready();
bool storage_wait_ready(unsigned long timeout_ms = 3000);
bool storage_exists(const char* path);
bool storage_ensure_dir(const char* path);
std::string storage_escape_lua_string(const std::string& input);
bool storage_read(const char* path, char* buf, size_t maxlen);
bool storage_write(const char* path, const char* data);
bool storage_append(const char* path, const char* data);
bool storage_delete(const char* path);
bool storage_remove(const char* path);
bool storage_is_dir(const char* path);
bool storage_mkdir(const char* path);
bool storage_copy(const char* src, const char* dst);
bool storage_move(const char* src, const char* dst);
// Binary-safe variants (NUL bytes allowed). write: append=false replaces the file. read: returns the
// number of bytes read, -1 if the file can't be opened.
bool storage_write_bytes(const char* path, const uint8_t* data, size_t len, bool append);
long storage_read_bytes(const char* path, size_t offset, uint8_t* buf, size_t len);
size_t storage_get_file_size(const char* path);
std::vector<std::string> storage_list_files(const char* dir, const char* extension);
std::vector<std::string> storage_list_dirs(const char* dir);
std::vector<DirEntry> storage_list_dir_entries(const char* dir);
std::vector<std::string> storage_list(const char* dir);