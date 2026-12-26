#ifndef BID_PACKAGE_H
#define BID_PACKAGE_H

#include "lexer.h"

typedef struct Requirement Requirement;

typedef struct Package {
    const char *name;
    const char *version;
    const char *root;
    Source *manifest;
    Requirement *requirements;
    struct Package *project;
    struct Package *next;
} Package;

Package *project_package(Source *entry, const char *root);
Package *import_package(Package *home, Source *source, Token token, const char **relative);

#endif
