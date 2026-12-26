/* SPDX-License-Identifier: GPL-2.0-or-later
   Copyright (C) 2026 littlejackal */
/* The patterns of the enforcement list. Built and run by logic.sh. */
#include <assert.h>
#include <string.h>
#include <stdio.h>
#include "sites.h"
int main(void){ char p[SITE];
#define C(a,b) assert(site_clean(a,p) && !strcmp(p,b))
#define N(a) assert(!site_clean(a,p))
#define F(a,b) assert(site_family(a,p) && !strcmp(p,b))
C("https://user:pw@WWW.Example.com:8443/a?b@c","www.example.com"); C(" *.example.com ","*.example.com"); C("example.com.","example.com"); C("localhost:80/x","localhost");
C("http://[::1]:80/","[::1]"); C("10.0.0.1","10.0.0.1"); C("mail.example.com/?u=http://x.org","mail.example.com");
N(""); N("*"); N("*."); N("a..b"); N("*.*.com"); N("ex*mple.com"); N("a,b"); N("https://"); N("[zz]"); N("[::1");
assert(site_matches("*.example.com","example.com")&&site_matches("*.example.com","a.b.example.com")&&!site_matches("*.example.com","badexample.com")&&!site_matches("example.com","www.example.com")&&site_matches("example.com","example.com"));
F("www.example.com","*.example.com"); F("example.com","*.example.com"); F("a.b.example.com","*.b.example.com"); F("bank.co.uk","*.bank.co.uk"); F("www.bank.co.uk","*.bank.co.uk"); F("www.td.ca","*.td.ca");
assert(!site_family("localhost",p)&&!site_family("10.0.0.1",p)&&!site_family("[::1]",p)); puts("sites ok"); return 0; }
