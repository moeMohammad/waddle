#pragma once

#include "waddle_core.h"

#include <memory>
#include <string>

namespace waddle {

class Document;

namespace print {

wdl_print_job* showDialog(void* owner, int pageCount, int currentPage);   // nullptr if cancelled
wdl_print_job* open(const std::string& printer, const std::string& outputFile, int firstPage, int lastPage);
bool printDocument(wdl_print_job& job, Document& document, const std::string& title, int pageCount);   // false if cancelled
void cancel(wdl_print_job& job);
void close(wdl_print_job* job);

} // namespace print
} // namespace waddle
