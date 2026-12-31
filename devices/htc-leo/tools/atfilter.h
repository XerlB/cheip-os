/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * atfilter.h: which AT commands the HD2 tools will send.
 * is_safe(): read-only queries only (default policy).
 * is_forbidden(): never sent, not even with --unsafe / --raw.
 */
#ifndef ATFILTER_H
#define ATFILTER_H

#include <string.h>
#include <ctype.h>

/* commands that only read or test; everything else needs --unsafe */
static int is_safe(const char *cmd)
{
	static const char *const fixed[] = {
		"AT", "ATI", "ATI0", "ATI1", "ATI2", "ATI3", "ATI4", "ATI5", "ATI6", "ATI7",
		"AT+GMI", "AT+GMM", "AT+GMR", "AT+GCAP", "AT+CGMI", "AT+CGMM", "AT+CGMR",
		"AT+CGSN", "AT+CIMI", "AT+CSQ", "AT+CPAS", "AT+CLCC", "AT+CNUM", "AT+CBC",
		"AT+CMEE=2",
	};
	char u[128];
	size_t n = strlen(cmd), l;
	if (n == 0 || n >= sizeof u)
		return 0;
	for (size_t i = 0; i <= n; i++)
		u[i] = toupper((unsigned char)cmd[i]);
	/* HELD BACK: on 29 Dec the phone froze (ping answered, ssh dead) right after
	 * AT+CFUN?, and the seven-query run of 23 Dec that froze it also contained it.
	 * The cause is not known (../FREEZE.md): it needs --unsafe / --raw, with
	 * the safety steps of that note done first. */
	if (!strncmp(u, "AT+CFUN", 7))
		return 0;
	for (size_t i = 0; i < sizeof fixed / sizeof fixed[0]; i++)
		if (!strcmp(u, fixed[i]))
			return 1;
	if (!strncmp(u, "AT+COPS=", 8))	/* =? starts a long network scan: not a plain read */
		return 0;
	/* AT+NAME?  (read the current value)  and  AT+NAME=?  (list the allowed values) */
	if (strncmp(u, "AT+", 3))
		return 0;
	l = n;
	if (u[l - 1] == '?' && l >= 5 && (u[l - 2] == '=' || isalnum((unsigned char)u[l - 2]))) {
		size_t k = 3, stop = (u[l - 2] == '=') ? l - 2 : l - 1;
		if (stop <= 3)
			return 0;
		for (; k < stop; k++)
			if (!isalnum((unsigned char)u[k]))
				return 0;
		return 1;
	}
	return 0;
}

/* never sent, even with --unsafe */
static int is_forbidden(const char *cmd)
{
	char u[128];
	size_t n = strlen(cmd);
	if (n >= sizeof u)
		return 1;
	for (size_t i = 0; i <= n; i++)
		u[i] = toupper((unsigned char)cmd[i]);
	return !strncmp(u, "ATD", 3) ||		/* dialling, emergency numbers included */
	       !strncmp(u, "AT@", 3) || !strncmp(u, "AT$", 3) ||	/* vendor / factory / NV commands */
	       !strncmp(u, "AT+HTC", 6) || strchr(u, ';');		/* chained commands */
}

#endif
