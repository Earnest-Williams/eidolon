#ifndef EIDOLON_COMPOSE_H
#define EIDOLON_COMPOSE_H

#include "cells.h"

/* Build requirements are a set. Device addresses are separate runtime bindings. */
typedef struct { unsigned optional; } compose_plan;

void compose_note(compose_plan *, const pci_cell *);
void compose_emit(const compose_plan *, void (*write)(const char *));

#endif
