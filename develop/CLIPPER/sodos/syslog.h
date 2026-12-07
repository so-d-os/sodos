/* SODOS: nao ha syslog; as chamadas nao fazem nada */
#ifndef HB_SODOS_SYSLOG_H
#define HB_SODOS_SYSLOG_H
#define LOG_EMERG 0
#define LOG_ALERT 1
#define LOG_CRIT 2
#define LOG_ERR 3
#define LOG_WARNING 4
#define LOG_NOTICE 5
#define LOG_INFO 6
#define LOG_DEBUG 7
#define LOG_USER 8
#define LOG_PID 1
#define LOG_CONS 2
static void openlog(const char* id, int opt, int fac) { (void)id; (void)opt; (void)fac; }
static void syslog(int pri, const char* fmt, ...) { (void)pri; (void)fmt; }
static void closelog(void) {}
#endif
