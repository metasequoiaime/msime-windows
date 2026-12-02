#pragma once

#include <windows.h>
#include "../../../engine/contracts/quick_phrase_pipe.h"

bool WriteOverlappedWithTimeout(HANDLE hPipeHandle, const void *data, DWORD size, DWORD &bytesWritten,
                                DWORD timeoutMs = 50);
QuickPhrasePipe::Result ReceivePhraseFrame(HANDLE pipe, const QuickPhrasePipe::Frame &frame, uint64_t focus,
                                           QuickPhrasePipe::Receiver &receiver, std::wstring &completed);
