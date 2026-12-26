/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the controls the print dialog has in both its forms, the plain one and the page of a property sheet. */
#pragma once

#include "printing.h"

/* What a person chooses about a job, apart from the printer. */
typedef struct Job {
	Device device;
	/* The PD_ flags of the program, and those of what was chosen on return. */
	DWORD flags;
	DWORD lowest, highest, copies;
	/* The pages, with room for as many ranges as the program has; the plain form has one. */
	PRINTPAGERANGE *ranges;
	DWORD count, room;
	/* Whether the ranges are typed in one field and the page in view can be chosen, as in the property sheet. */
	BOOL sheet;
} Job;

enum { CURRENT_PAGE = rad4 };

void job_layout(Template *made, BOOL sheet);
void job_show(HWND window, Job *job);
/* FALSE after telling the person what is wrong with what was typed. */
BOOL job_take(HWND window, Job *job);
/* What the commands of the shared controls do; FALSE for the others. Told whether another printer was chosen. */
BOOL job_command(HWND window, Job *job, WPARAM wparam, BOOL *changed);
/* Where the copies are told: in the settings when the program asks for that, else in what is given back beside them. */
void job_copies(Job *job);
