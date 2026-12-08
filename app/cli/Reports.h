#pragma once
// =============================================================================
// Reports.h — turning logged data into files and text (operations 9, 10, 12).
//
//   writeCsv()       one row per logged second, header row first
//   reportText()     the human summary: test info + Statistics summary
//   tailFile()       last N lines of the log file (`log --tail 50`)
//
// Kept apart from CommandLoop so the CSV format can be unit-tested.
// =============================================================================

#include "../core/Statistics.h"
#include "../storage/Database.h"

#include <string>
#include <vector>

// Column order of the CSV export.
extern const char* const kCsvHeader;

std::string csvRow(const Sample& s);
bool writeCsv(const std::string& path, const std::vector<Sample>& samples, std::string* error);
std::string reportText(const TestRecord& test, const Summary& summary);
std::vector<std::string> tailFile(const std::string& path, std::size_t lines);
