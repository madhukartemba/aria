#pragma once

// Tiny DNS server for the setup access point: answers every A query with
// 192.168.4.1, so phones open the setup page as a captive portal.
void captive_dns_start(void);
void captive_dns_stop(void);
