#ifndef REPORT_H
#define REPORT_H

#include "protocol.h"

void report_print_stdout(const CaptureList *list, FilterMode mode);
int  report_save_to_file(const CaptureList *list, FilterMode mode, const char *filename);

#endif /* REPORT_H */