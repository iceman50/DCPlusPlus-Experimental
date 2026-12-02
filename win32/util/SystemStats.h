/* Copyright (C) 2026 iceman50. GPL-3.0-or-later. */
#ifndef DCPLUSPLUS_SYSTEM_STATS_H
#define DCPLUSPLUS_SYSTEM_STATS_H

#include <string>

#include <dcpp/util/StatsTemplate.h>

namespace SystemStats {

/** Everything a report can show, read from the system right now. Contains no host, user, drive label
 * or serial number; network drives are left out because asking an unreachable one can freeze the window. */
dcpp::StatsTemplate::Values collect();

/** One report ("stats", "netstat", "diskinfo", "diskfree", "uptime", "osinfo", "cinfo" or "libs"),
 * laid out by the user's StatsTemplates.txt where it has that section and by the built-in template
 * (the BDC++ layout, or Markdown for RTF0 when `rich`) otherwise. Does not send anything. */
dcpp::StatsTemplate::Result report(const std::string& name, bool rich);

/** The name people know a Windows edition by, from the edition ID Windows records ("Professional" -> "Pro",
 * "IoTEnterpriseS" -> "IoT Enterprise LTSC"). A long-term servicing edition (an ID ending in S) gets the year of its
 * release where the build number tells it ("Enterprise LTSC 2021"). An ID that is not known is returned as it is. */
std::string windowsEditionName(const std::string& editionId, unsigned build);

/** BDC++'s way of writing a duration: up to three units, such as "1 week 2 days 3 hours". */
std::string formatDuration(uint64_t seconds, size_t levels = 3);

/** Opens the user's StatsTemplates.txt in their text editor, writing the built-in layouts to it first if it does
 * not exist. Throws dcpp::Exception. */
void openTemplateFile();

/** Replaces every layout with the built-in ones, keeping the previous file as StatsTemplates.txt.bak.
 * Throws dcpp::Exception. */
void resetTemplates();

}

#endif
