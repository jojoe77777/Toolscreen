#pragma once

#include "platform/crash_handler.h"

#include <Windows.h>

#include <cstdio>
#include <exception>
#include <string>

class SE_Exception : public std::exception {
  public:
    SE_Exception(unsigned int code, EXCEPTION_POINTERS* info) : m_code(code), m_info(info) {}

    unsigned int getCode() const { return m_code; }
    EXCEPTION_POINTERS* getInfo() const { return m_info; }

    const char* what() const noexcept override {
        static char buffer[128];
        snprintf(buffer, sizeof(buffer), "Structured Exception: 0x%08X", m_code);
        return buffer;
    }

  private:
    unsigned int m_code;
    EXCEPTION_POINTERS* m_info;
};

void LogException(const std::string& context, DWORD exceptionCode, EXCEPTION_POINTERS* exceptionInfo = nullptr);
LONG WINAPI CustomUnhandledExceptionFilter(EXCEPTION_POINTERS* exceptionInfo);
void SEHTranslator(unsigned int code, EXCEPTION_POINTERS* info);
