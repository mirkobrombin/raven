/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* raven-html: markup as a walk over what the parser made of it. */
#include <stdlib.h>
#include <string.h>
#include "gumbo.h"
#include "html.h"

enum { MOST_ATTRIBUTES = 256, DEEPEST = 2000 };

static void walk(const GumboNode *node, const html_sink *sink, void *context, int depth);

static void walk_children(const GumboVector *children, const html_sink *sink, void *context, int depth)
{
	unsigned index;
	for (index = 0; index < children->length; ++index)
		walk(children->data[index], sink, context, depth + 1);
}

static void walk_element(const GumboElement *element, const html_sink *sink, void *context, int depth)
{
	const char *names[MOST_ATTRIBUTES], *values[MOST_ATTRIBUTES], *tag = gumbo_normalized_tagname(element->tag);
	char own[64];
	unsigned count;
	/* An element the parser has no name for keeps the one it was written with. */
	if (!*tag) {
		GumboStringPiece written = element->original_tag;
		size_t length;
		gumbo_tag_from_original_text(&written);
		length = written.length < sizeof own ? written.length : sizeof own - 1;
		if (written.data)
			memcpy(own, written.data, length);
		own[written.data ? length : 0] = 0;
		for (length = 0; own[length]; ++length)
			if (own[length] >= 'A' && own[length] <= 'Z')
				own[length] += 'a' - 'A';
		tag = own;
	}
	for (count = 0; count < element->attributes.length && count < MOST_ATTRIBUTES; ++count) {
		const GumboAttribute *const one = element->attributes.data[count];
		names[count] = one->name;
		values[count] = one->value;
	}
	sink->open(context, tag, (int)count, names, values);
	if (depth < DEEPEST)
		walk_children(&element->children, sink, context, depth);
	sink->close(context);
}

static void walk(const GumboNode *node, const html_sink *sink, void *context, int depth)
{
	switch (node->type) {
	case GUMBO_NODE_ELEMENT:
	case GUMBO_NODE_TEMPLATE:
		walk_element(&node->v.element, sink, context, depth);
		break;
	case GUMBO_NODE_TEXT:
	case GUMBO_NODE_CDATA:
	case GUMBO_NODE_WHITESPACE:
		sink->text(context, node->v.text.text);
		break;
	case GUMBO_NODE_COMMENT:
		sink->comment(context, node->v.text.text);
		break;
	default:
		break;
	}
}

BOOL html_walk(const char *markup, size_t length, const char *into, const html_sink *sink, void *context)
{
	GumboOptions options = kGumboDefaultOptions;
	GumboOutput *output;
	options.max_errors = 0;
	if (into)
		options.fragment_context = gumbo_tag_enum(into);
	if (into && options.fragment_context == GUMBO_TAG_UNKNOWN)
		options.fragment_context = GUMBO_TAG_BODY;
	if (!(output = gumbo_parse_with_options(&options, markup, length)))
		return FALSE;
	if (into) {
		/* The parser puts a fragment into a root of its own. */
		walk_children(&output->root->v.element.children, sink, context, 0);
	} else {
		const GumboDocument *const document = &output->document->v.document;
		if (document->has_doctype)
			sink->doctype(context, document->name, document->public_identifier, document->system_identifier);
		walk_children(&document->children, sink, context, 0);
	}
	gumbo_destroy_output(&options, output);
	return TRUE;
}
