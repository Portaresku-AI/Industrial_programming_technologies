// Журнал службы: строки с отметкой времени в stderr (их собирает journald)
// и, при необходимости, дополнительно в файл.
#pragma once

#include <string>

namespace tsch {

void logSetFile(const std::string& path);
void logInfo(const std::string& msg);
void logWarn(const std::string& msg);
void logError(const std::string& msg);

}  // namespace tsch
