#ifndef SMBITA_VITA_SERVICES_H
#define SMBITA_VITA_SERVICES_H
void smbita_services_shutdown(void);
#ifdef __vita__
void smbita_setup_qa_saves(void);
#else
/* Host test isolation; not a release-game file-picker feature. */
void smbita_test_userdata_root(const char *path);
#endif
#endif
