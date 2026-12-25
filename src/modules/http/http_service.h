#pragma once

#include <string>

struct HttpResponse {
    int status_code = -1;
    bool ok = false;
    std::string body;
    std::string error;
};

HttpResponse http_fetch(const char* url, int timeout_ms = 10000);
bool http_fetch_start(const char* url, int timeout_ms, const char** err);
const char* http_fetch_status();
bool http_fetch_result(HttpResponse& response, const char** err);
void http_cleanup();
