#include "ring.h"

#include <lexbor/html/html.h>

#include <lexbor/css/css.h>
#include <lexbor/selectors/selectors.h>
#include <lexbor/encoding/encoding.h>

#define RING_HTML_DOC "HTML_DOC"
#define RING_HTML_NODE "HTML_NODE"
#define RING_HTML_PARSER "HTML_PARSER"

void free_html_doc(void *pState, void *pDoc)
{
	if (pDoc != NULL)
	{
		lxb_html_document_destroy((lxb_html_document_t *)pDoc);
	}
}

static lxb_html_document_t *parse_document(const lxb_char_t *data, size_t length, bool scripting)
{
	lxb_html_parser_t *parser = lxb_html_parser_create();
	if (parser == NULL)
	{
		return NULL;
	}

	if (lxb_html_parser_init(parser) != LXB_STATUS_OK)
	{
		lxb_html_parser_destroy(parser);
		return NULL;
	}

	lxb_html_parser_scripting_set(parser, scripting);

	lxb_html_document_t *document = lxb_html_parse(parser, data, length);

	lxb_html_parser_destroy(parser);

	return document;
}

RING_FUNC(ring_html_parse)
{
	if ((RING_API_PARACOUNT != 1 && RING_API_PARACOUNT != 2) || !RING_API_ISSTRING(1))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	const lxb_char_t *html = (const lxb_char_t *)RING_API_GETSTRING(1);
	size_t html_len = (size_t)RING_API_GETSTRINGSIZE(1);
	bool scripting = false;
	if (RING_API_PARACOUNT == 2)
	{
		if (!RING_API_ISNUMBER(2))
		{
			RING_API_ERROR(RING_API_BADPARATYPE);
			return;
		}
		scripting = (RING_API_GETNUMBER(2) != 0);
	}

	lxb_html_document_t *document = parse_document(html, html_len, scripting);
	if (document == NULL)
	{
		RING_API_ERROR("Failed to parse HTML.");
		return;
	}

	RING_API_RETMANAGEDCPOINTER(document, RING_HTML_DOC, free_html_doc);
}

static const lxb_encoding_data_t *detect_encoding_data(const lxb_char_t *data, size_t length)
{
	lxb_encoding_t encoding = lxb_encoding_bom_sniff(data, length);

	if (encoding == LXB_ENCODING_DEFAULT || encoding == LXB_ENCODING_UNDEFINED || encoding == LXB_ENCODING_AUTO)
	{
		lxb_html_encoding_t *em = lxb_html_encoding_create();
		if (em != NULL && lxb_html_encoding_init(em) == LXB_STATUS_OK)
		{
			size_t name_length = 0;
			const lxb_char_t *name = lxb_html_encoding_prescan(em, data, data + length, &name_length);
			if (name != NULL)
			{
				encoding = lxb_encoding_prescan_validate(name, name_length);
			}
		}
		if (em != NULL)
		{
			lxb_html_encoding_destroy(em, true);
		}
	}

	if (encoding == LXB_ENCODING_DEFAULT || encoding == LXB_ENCODING_UNDEFINED || encoding == LXB_ENCODING_AUTO ||
		encoding == LXB_ENCODING_REPLACEMENT)
	{
		encoding = LXB_ENCODING_UTF_8;
	}

	return lxb_encoding_data(encoding);
}

static size_t utf8_encode_codepoint(uint32_t cp, lxb_char_t *out)
{
	if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
	{
		cp = 0xFFFD;
	}

	if (cp < 0x80)
	{
		out[0] = (lxb_char_t)cp;
		return 1;
	}
	if (cp < 0x800)
	{
		out[0] = (lxb_char_t)(0xC0 | (cp >> 6));
		out[1] = (lxb_char_t)(0x80 | (cp & 0x3F));
		return 2;
	}
	if (cp < 0x10000)
	{
		out[0] = (lxb_char_t)(0xE0 | (cp >> 12));
		out[1] = (lxb_char_t)(0x80 | ((cp >> 6) & 0x3F));
		out[2] = (lxb_char_t)(0x80 | (cp & 0x3F));
		return 3;
	}

	out[0] = (lxb_char_t)(0xF0 | (cp >> 18));
	out[1] = (lxb_char_t)(0x80 | ((cp >> 12) & 0x3F));
	out[2] = (lxb_char_t)(0x80 | ((cp >> 6) & 0x3F));
	out[3] = (lxb_char_t)(0x80 | (cp & 0x3F));
	return 4;
}

static lxb_char_t *decode_to_utf8(const lxb_encoding_data_t *enc_data, const lxb_char_t *data, size_t length, size_t *out_length)
{
	lxb_encoding_decode_t decode;
	lxb_codepoint_t cpbuf[1024];
	static const lxb_codepoint_t replacement[] = {0xFFFD};
	lxb_char_t *out;
	size_t out_used = 0;
	const lxb_char_t *p = data;
	const lxb_char_t *end = data + length;
	lxb_status_t status;

	*out_length = 0;

	if (enc_data == NULL || enc_data->decode == NULL)
	{
		return NULL;
	}

	out = (lxb_char_t *)lexbor_malloc(length * 4 + 16);
	if (out == NULL)
	{
		return NULL;
	}

	status = lxb_encoding_decode_init(&decode, enc_data, cpbuf, sizeof(cpbuf) / sizeof(cpbuf[0]));
	if (status != LXB_STATUS_OK)
	{
		lexbor_free(out);
		return NULL;
	}

	lxb_encoding_decode_replace_set(&decode, replacement, 1);

	do
	{
		status = enc_data->decode(&decode, &p, end);

		for (size_t i = 0; i < lxb_encoding_decode_buf_used(&decode); i++)
		{
			out_used += utf8_encode_codepoint(cpbuf[i], out + out_used);
		}
		lxb_encoding_decode_buf_used_set(&decode, 0);
	}
	while (status == LXB_STATUS_SMALL_BUFFER);

	do
	{
		status = lxb_encoding_decode_finish(&decode);

		for (size_t i = 0; i < lxb_encoding_decode_buf_used(&decode); i++)
		{
			out_used += utf8_encode_codepoint(cpbuf[i], out + out_used);
		}
		lxb_encoding_decode_buf_used_set(&decode, 0);
	}
	while (status == LXB_STATUS_SMALL_BUFFER);

	*out_length = out_used;
	return out;
}

RING_FUNC(ring_html_detect_encoding)
{
	if (RING_API_PARACOUNT != 1 || !RING_API_ISSTRING(1))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	const lxb_char_t *data = (const lxb_char_t *)RING_API_GETSTRING(1);
	size_t data_len = (size_t)RING_API_GETSTRINGSIZE(1);

	const lxb_encoding_data_t *enc_data = detect_encoding_data(data, data_len);

	if (enc_data != NULL && enc_data->name != NULL)
	{
		RING_API_RETSTRING((const char *)enc_data->name);
	}
	else
	{
		RING_API_RETSTRING("utf-8");
	}
}

RING_FUNC(ring_html_parse_bytes)
{
	if (RING_API_PARACOUNT != 2 || !RING_API_ISSTRING(1) || !RING_API_ISNUMBER(2))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	const lxb_char_t *data = (const lxb_char_t *)RING_API_GETSTRING(1);
	size_t data_len = (size_t)RING_API_GETSTRINGSIZE(1);
	bool scripting = (RING_API_GETNUMBER(2) != 0);

	const lxb_encoding_data_t *enc_data = detect_encoding_data(data, data_len);
	lxb_html_document_t *document = NULL;

	if (enc_data == NULL || enc_data->encoding == LXB_ENCODING_UTF_8)
	{
		lxb_encoding_utf_8_skip_bom(&data, &data_len);
		document = parse_document(data, data_len, scripting);
	}
	else
	{
		const lxb_char_t *p = data;
		size_t length = data_len;

		if (enc_data->encoding == LXB_ENCODING_UTF_16LE)
		{
			lxb_encoding_utf_16le_skip_bom(&p, &length);
		}
		else if (enc_data->encoding == LXB_ENCODING_UTF_16BE)
		{
			lxb_encoding_utf_16be_skip_bom(&p, &length);
		}

		size_t decoded_len = 0;
		lxb_char_t *decoded = decode_to_utf8(enc_data, p, length, &decoded_len);
		if (decoded == NULL)
		{
			RING_API_ERROR("Failed to decode HTML bytes.");
			return;
		}

		document = parse_document(decoded, decoded_len, scripting);
		lexbor_free(decoded);
	}

	if (document == NULL)
	{
		RING_API_ERROR("Failed to parse HTML.");
		return;
	}

	RING_API_RETMANAGEDCPOINTER(document, RING_HTML_DOC, free_html_doc);
}

RING_FUNC(ring_html_get_body)
{
	if (RING_API_PARACOUNT != 1 || !RING_API_ISCPOINTER(1))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_html_document_t *document = (lxb_html_document_t *)RING_API_GETCPOINTER(1, RING_HTML_DOC);
	if (document != NULL)
	{
		lxb_html_body_element_t *body = lxb_html_document_body_element(document);
		if (body != NULL)
		{

			RING_API_RETMANAGEDCPOINTER(body, RING_HTML_NODE, NULL);
		}
	}
}

static lxb_status_t find_callback(lxb_dom_node_t *node, lxb_css_selector_specificity_t spec, void *ctx)
{
	lxb_dom_collection_t *collection = (lxb_dom_collection_t *)ctx;
	return lxb_dom_collection_append(collection, node);
}

RING_FUNC(ring_html_find)
{
	if (RING_API_PARACOUNT != 2 || !RING_API_ISCPOINTER(1) || !RING_API_ISSTRING(2))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}

	lxb_dom_node_t *root_node = NULL;
	lxb_html_document_t *doc_ptr = NULL;

	List *pList = RING_API_GETLIST(1);
	if (ring_vm_api_iscpointerlist(RING_API_STATE, pList))
	{
		const char *cType = ring_list_getstring(pList, 2);
		if (strcmp(cType, RING_HTML_DOC) == 0)
		{
			doc_ptr = (lxb_html_document_t *)ring_list_getpointer(pList, 1);
			root_node = lxb_dom_interface_node(doc_ptr);
		}
		else if (strcmp(cType, RING_HTML_NODE) == 0)
		{
			root_node = (lxb_dom_node_t *)ring_list_getpointer(pList, 1);
			doc_ptr = (lxb_html_document_t *)root_node->owner_document;
		}
	}

	if (root_node == NULL || doc_ptr == NULL)
	{
		RING_API_ERROR("Invalid document or node pointer provided to find().");
		return;
	}

	const lxb_char_t *selector_str = (const lxb_char_t *)RING_API_GETSTRING(2);
	size_t selector_len = (size_t)RING_API_GETSTRINGSIZE(2);

	lxb_status_t status;
	lxb_css_parser_t *parser = lxb_css_parser_create();
	status = lxb_css_parser_init(parser, NULL);

	lxb_css_selector_list_t *list = lxb_css_selectors_parse(parser, selector_str, selector_len);
	if (list == NULL)
	{
		RING_API_ERROR("Failed to parse CSS selector.");
		lxb_css_parser_destroy(parser, true);
		return;
	}

	lxb_selectors_t *selectors = lxb_selectors_create();
	status = lxb_selectors_init(selectors);
	if (status != LXB_STATUS_OK)
	{
		RING_API_ERROR("Failed to init selectors object.");
		lxb_css_selector_list_destroy(list);
		lxb_css_parser_destroy(parser, true);
		lxb_selectors_destroy(selectors, true);
		return;
	}

	lxb_dom_collection_t *collection = lxb_dom_collection_make(&doc_ptr->dom_document, 16);

	status = lxb_selectors_find(selectors, root_node, list, find_callback, collection);

	List *pResultList = RING_API_NEWLIST;

	if (collection != NULL)
	{
		for (size_t i = 0; i < lxb_dom_collection_length(collection); i++)
		{
			lxb_dom_element_t *element = lxb_dom_collection_element(collection, i);
			List *pNodeList = ring_list_newlist_gc(RING_API_STATE, pResultList);

			ring_list_addcpointer_gc(RING_API_STATE, pNodeList, element, RING_HTML_NODE);
		}
	}

	lxb_dom_collection_destroy(collection, true);
	lxb_css_selector_list_destroy(list);
	lxb_selectors_destroy(selectors, true);
	lxb_css_parser_destroy(parser, true);

	RING_API_RETLIST(pResultList);
}

RING_FUNC(ring_html_find_attr)
{
	if (RING_API_PARACOUNT != 3 || !RING_API_ISCPOINTER(1) || !RING_API_ISSTRING(2) || !RING_API_ISSTRING(3))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}

	lxb_dom_node_t *root_node = NULL;
	lxb_html_document_t *doc_ptr = NULL;

	List *pList = RING_API_GETLIST(1);
	if (ring_vm_api_iscpointerlist(RING_API_STATE, pList))
	{
		const char *cType = ring_list_getstring(pList, 2);
		if (strcmp(cType, RING_HTML_DOC) == 0)
		{
			doc_ptr = (lxb_html_document_t *)ring_list_getpointer(pList, 1);
			root_node = lxb_dom_interface_node(doc_ptr);
		}
		else if (strcmp(cType, RING_HTML_NODE) == 0)
		{
			root_node = (lxb_dom_node_t *)ring_list_getpointer(pList, 1);
			doc_ptr = (lxb_html_document_t *)root_node->owner_document;
		}
	}

	if (root_node == NULL || doc_ptr == NULL)
	{
		RING_API_ERROR("Invalid document or node pointer provided to find_attr().");
		return;
	}

	const lxb_char_t *selector_str = (const lxb_char_t *)RING_API_GETSTRING(2);
	size_t selector_len = (size_t)RING_API_GETSTRINGSIZE(2);
	const lxb_char_t *attr_name = (const lxb_char_t *)RING_API_GETSTRING(3);
	size_t attr_name_len = (size_t)RING_API_GETSTRINGSIZE(3);

	lxb_status_t status;
	lxb_css_parser_t *parser = lxb_css_parser_create();
	status = lxb_css_parser_init(parser, NULL);

	lxb_css_selector_list_t *list = lxb_css_selectors_parse(parser, selector_str, selector_len);
	if (list == NULL)
	{
		RING_API_ERROR("Failed to parse CSS selector.");
		lxb_css_parser_destroy(parser, true);
		return;
	}

	lxb_selectors_t *selectors = lxb_selectors_create();
	status = lxb_selectors_init(selectors);
	if (status != LXB_STATUS_OK)
	{
		RING_API_ERROR("Failed to init selectors object.");
		lxb_css_selector_list_destroy(list);
		lxb_css_parser_destroy(parser, true);
		lxb_selectors_destroy(selectors, true);
		return;
	}

	lxb_dom_collection_t *collection = lxb_dom_collection_make(&doc_ptr->dom_document, 16);

	status = lxb_selectors_find(selectors, root_node, list, find_callback, collection);

	List *pResultList = RING_API_NEWLIST;

	if (collection != NULL)
	{
		for (size_t i = 0; i < lxb_dom_collection_length(collection); i++)
		{
			lxb_dom_element_t *element = lxb_dom_collection_element(collection, i);
			size_t value_len;
			const lxb_char_t *value = lxb_dom_element_get_attribute(element, attr_name, attr_name_len, &value_len);
			if (value != NULL)
			{
				ring_list_addstring2_gc(RING_API_STATE, pResultList, (const char *)value, (int)value_len);
			}
		}
	}

	lxb_dom_collection_destroy(collection, true);
	lxb_css_selector_list_destroy(list);
	lxb_selectors_destroy(selectors, true);
	lxb_css_parser_destroy(parser, true);

	RING_API_RETLIST(pResultList);
}

RING_FUNC(ring_html_node_text)
{
	if (RING_API_PARACOUNT != 1 || !RING_API_ISCPOINTER(1))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_dom_node_t *node = (lxb_dom_node_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);
	if (node != NULL)
	{
		size_t len;
		const lxb_char_t *text = lxb_dom_node_text_content(node, &len);
		if (text != NULL)
		{
			RING_API_RETSTRING2((const char *)text, (int)len);
		}
	}
}

RING_FUNC(ring_html_node_html)
{
	if (RING_API_PARACOUNT != 1 || !RING_API_ISCPOINTER(1))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_dom_node_t *node = (lxb_dom_node_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);
	if (node != NULL && node->type == LXB_DOM_NODE_TYPE_ELEMENT)
	{
		lexbor_str_t str = {0};
		lxb_status_t status = lxb_html_serialize_tree_str(node, &str);

		if (status == LXB_STATUS_OK)
		{
			RING_API_RETSTRING2((const char *)lexbor_str_data(&str), (int)lexbor_str_length(&str));
			lexbor_str_destroy(&str, node->owner_document->text, false);
		}
	}
}

RING_FUNC(ring_html_node_tag)
{
	if (RING_API_PARACOUNT != 1 || !RING_API_ISCPOINTER(1))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_dom_element_t *element = (lxb_dom_element_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);
	if (element != NULL)
	{
		size_t len;
		const lxb_char_t *tag = lxb_dom_element_tag_name(element, &len);
		if (tag != NULL)
		{
			RING_API_RETSTRING2((const char *)tag, (int)len);
		}
	}
}

RING_FUNC(ring_html_node_attr)
{
	if (RING_API_PARACOUNT != 2 || !RING_API_ISCPOINTER(1) || !RING_API_ISSTRING(2))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_dom_element_t *element = (lxb_dom_element_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);
	const lxb_char_t *attr_name = (const lxb_char_t *)RING_API_GETSTRING(2);
	size_t attr_name_len = (size_t)RING_API_GETSTRINGSIZE(2);

	if (element != NULL)
	{
		size_t value_len;
		const lxb_char_t *value = lxb_dom_element_get_attribute(element, attr_name, attr_name_len, &value_len);
		if (value != NULL)
		{
			RING_API_RETSTRING2((const char *)value, (int)value_len);
		}
	}
}

RING_FUNC(ring_html_node_parent)
{
	if (RING_API_PARACOUNT != 1 || !RING_API_ISCPOINTER(1))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_dom_node_t *node = (lxb_dom_node_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);
	if (node != NULL && node->parent != NULL)
	{

		if (node->parent->type == LXB_DOM_NODE_TYPE_ELEMENT)
		{

			RING_API_RETMANAGEDCPOINTER(node->parent, RING_HTML_NODE, NULL);
		}
	}
}

RING_FUNC(ring_html_node_next_sibling)
{
	if (RING_API_PARACOUNT != 1 || !RING_API_ISCPOINTER(1))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_dom_node_t *node = (lxb_dom_node_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);
	if (node != NULL)
	{
		lxb_dom_node_t *sibling = node->next;

		while (sibling != NULL && sibling->type != LXB_DOM_NODE_TYPE_ELEMENT)
		{
			sibling = sibling->next;
		}
		if (sibling != NULL)
		{

			RING_API_RETMANAGEDCPOINTER(sibling, RING_HTML_NODE, NULL);
		}
	}
}

RING_FUNC(ring_html_node_prev_sibling)
{
	if (RING_API_PARACOUNT != 1 || !RING_API_ISCPOINTER(1))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_dom_node_t *node = (lxb_dom_node_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);
	if (node != NULL)
	{
		lxb_dom_node_t *sibling = node->prev;

		while (sibling != NULL && sibling->type != LXB_DOM_NODE_TYPE_ELEMENT)
		{
			sibling = sibling->prev;
		}
		if (sibling != NULL)
		{

			RING_API_RETMANAGEDCPOINTER(sibling, RING_HTML_NODE, NULL);
		}
	}
}

RING_FUNC(ring_html_node_children)
{
	if (RING_API_PARACOUNT != 1 || !RING_API_ISCPOINTER(1))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_dom_node_t *node = (lxb_dom_node_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);
	List *pResultList = RING_API_NEWLIST;

	if (node != NULL)
	{
		lxb_dom_node_t *child = node->first_child;
		while (child != NULL)
		{

			if (child->type == LXB_DOM_NODE_TYPE_ELEMENT)
			{
				List *pNodeList = ring_list_newlist_gc(RING_API_STATE, pResultList);

				ring_list_addcpointer_gc(RING_API_STATE, pNodeList, child, RING_HTML_NODE);
			}
			child = child->next;
		}
	}
	RING_API_RETLIST(pResultList);
}

RING_FUNC(ring_html_node_has_attr)
{
	if (RING_API_PARACOUNT != 2 || !RING_API_ISCPOINTER(1) || !RING_API_ISSTRING(2))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_dom_element_t *element = (lxb_dom_element_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);
	const lxb_char_t *attr_name = (const lxb_char_t *)RING_API_GETSTRING(2);
	size_t attr_name_len = (size_t)RING_API_GETSTRINGSIZE(2);

	if (element != NULL)
	{
		bool result = lxb_dom_element_has_attribute(element, attr_name, attr_name_len);
		RING_API_RETNUMBER(result);
	}
	else
	{
		RING_API_RETNUMBER(0);
	}
}

RING_FUNC(ring_html_create_element)
{
	if (RING_API_PARACOUNT != 2 || !RING_API_ISCPOINTER(1) || !RING_API_ISSTRING(2))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_html_document_t *document = (lxb_html_document_t *)RING_API_GETCPOINTER(1, RING_HTML_DOC);
	const lxb_char_t *tag_name = (const lxb_char_t *)RING_API_GETSTRING(2);
	size_t tag_name_len = (size_t)RING_API_GETSTRINGSIZE(2);

	if (document == NULL)
	{
		RING_API_ERROR("Invalid document pointer.");
		return;
	}

	lxb_dom_element_t *element = lxb_dom_document_create_element(&document->dom_document, tag_name, tag_name_len, NULL);
	if (element == NULL)
	{
		RING_API_ERROR("Failed to create element.");
		return;
	}

	RING_API_RETMANAGEDCPOINTER(element, RING_HTML_NODE, NULL);
}

RING_FUNC(ring_html_create_text_node)
{
	if (RING_API_PARACOUNT != 2 || !RING_API_ISCPOINTER(1) || !RING_API_ISSTRING(2))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_html_document_t *document = (lxb_html_document_t *)RING_API_GETCPOINTER(1, RING_HTML_DOC);
	const lxb_char_t *text = (const lxb_char_t *)RING_API_GETSTRING(2);
	size_t text_len = (size_t)RING_API_GETSTRINGSIZE(2);

	if (document == NULL)
	{
		RING_API_ERROR("Invalid document pointer.");
		return;
	}

	lxb_dom_text_t *text_node = lxb_dom_document_create_text_node(&document->dom_document, text, text_len);
	if (text_node == NULL)
	{
		RING_API_ERROR("Failed to create text node.");
		return;
	}

	RING_API_RETMANAGEDCPOINTER(text_node, RING_HTML_NODE, NULL);
}

RING_FUNC(ring_html_node_append_child)
{
	if (RING_API_PARACOUNT != 2 || !RING_API_ISCPOINTER(1) || !RING_API_ISCPOINTER(2))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_dom_node_t *parent = (lxb_dom_node_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);
	lxb_dom_node_t *child = (lxb_dom_node_t *)RING_API_GETCPOINTER(2, RING_HTML_NODE);

	if (parent == NULL || child == NULL)
	{
		RING_API_ERROR("Invalid node pointer.");
		return;
	}

	lxb_dom_node_insert_child(parent, child);
	RING_API_RETNUMBER(1);
}

RING_FUNC(ring_html_node_insert_before)
{
	if (RING_API_PARACOUNT != 2 || !RING_API_ISCPOINTER(1) || !RING_API_ISCPOINTER(2))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_dom_node_t *target = (lxb_dom_node_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);
	lxb_dom_node_t *new_node = (lxb_dom_node_t *)RING_API_GETCPOINTER(2, RING_HTML_NODE);

	if (target == NULL || new_node == NULL)
	{
		RING_API_ERROR("Invalid node pointer.");
		return;
	}

	lxb_dom_node_insert_before(target, new_node);
	RING_API_RETNUMBER(1);
}

RING_FUNC(ring_html_node_insert_after)
{
	if (RING_API_PARACOUNT != 2 || !RING_API_ISCPOINTER(1) || !RING_API_ISCPOINTER(2))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_dom_node_t *target = (lxb_dom_node_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);
	lxb_dom_node_t *new_node = (lxb_dom_node_t *)RING_API_GETCPOINTER(2, RING_HTML_NODE);

	if (target == NULL || new_node == NULL)
	{
		RING_API_ERROR("Invalid node pointer.");
		return;
	}

	lxb_dom_node_insert_after(target, new_node);
	RING_API_RETNUMBER(1);
}

RING_FUNC(ring_html_node_remove)
{
	if (RING_API_PARACOUNT != 1 || !RING_API_ISCPOINTER(1))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_dom_node_t *node = (lxb_dom_node_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);

	if (node == NULL)
	{
		RING_API_ERROR("Invalid node pointer.");
		return;
	}

	lxb_dom_node_remove(node);
	RING_API_RETNUMBER(1);
}

RING_FUNC(ring_html_node_set_attr)
{
	if (RING_API_PARACOUNT != 3 || !RING_API_ISCPOINTER(1) || !RING_API_ISSTRING(2) || !RING_API_ISSTRING(3))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_dom_element_t *element = (lxb_dom_element_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);
	const lxb_char_t *attr_name = (const lxb_char_t *)RING_API_GETSTRING(2);
	size_t attr_name_len = (size_t)RING_API_GETSTRINGSIZE(2);
	const lxb_char_t *attr_value = (const lxb_char_t *)RING_API_GETSTRING(3);
	size_t attr_value_len = (size_t)RING_API_GETSTRINGSIZE(3);

	if (element == NULL)
	{
		RING_API_ERROR("Invalid element pointer.");
		return;
	}

	lxb_dom_attr_t *attr = lxb_dom_element_set_attribute(element, attr_name, attr_name_len, attr_value, attr_value_len);
	if (attr == NULL)
	{
		RING_API_ERROR("Failed to set attribute.");
		return;
	}

	RING_API_RETNUMBER(1);
}

RING_FUNC(ring_html_node_remove_attr)
{
	if (RING_API_PARACOUNT != 2 || !RING_API_ISCPOINTER(1) || !RING_API_ISSTRING(2))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_dom_element_t *element = (lxb_dom_element_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);
	const lxb_char_t *attr_name = (const lxb_char_t *)RING_API_GETSTRING(2);
	size_t attr_name_len = (size_t)RING_API_GETSTRINGSIZE(2);

	if (element == NULL)
	{
		RING_API_ERROR("Invalid element pointer.");
		return;
	}

	lxb_dom_element_remove_attribute(element, attr_name, attr_name_len);
	RING_API_RETNUMBER(1);
}

RING_FUNC(ring_html_node_get_all_attrs)
{
	if (RING_API_PARACOUNT != 1 || !RING_API_ISCPOINTER(1))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_dom_element_t *element = (lxb_dom_element_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);

	List *pResultList = RING_API_NEWLIST;

	if (element != NULL)
	{
		lxb_dom_attr_t *attr = lxb_dom_element_first_attribute(element);
		while (attr != NULL)
		{
			size_t name_len, value_len;
			const lxb_char_t *name = lxb_dom_attr_local_name(attr, &name_len);
			const lxb_char_t *value = lxb_dom_attr_value(attr, &value_len);

			List *pAttrPair = ring_list_newlist_gc(RING_API_STATE, pResultList);
			ring_list_addstring2_gc(RING_API_STATE, pAttrPair, (const char *)name, (int)name_len);
			if (value != NULL)
			{
				ring_list_addstring2_gc(RING_API_STATE, pAttrPair, (const char *)value, (int)value_len);
			}
			else
			{
				ring_list_addstring_gc(RING_API_STATE, pAttrPair, "");
			}

			attr = lxb_dom_element_next_attribute(attr);
		}
	}

	RING_API_RETLIST(pResultList);
}

RING_FUNC(ring_html_node_set_inner_text)
{
	if (RING_API_PARACOUNT != 2 || !RING_API_ISCPOINTER(1) || !RING_API_ISSTRING(2))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_dom_node_t *node = (lxb_dom_node_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);
	const lxb_char_t *text = (const lxb_char_t *)RING_API_GETSTRING(2);
	size_t text_len = (size_t)RING_API_GETSTRINGSIZE(2);

	if (node == NULL)
	{
		RING_API_ERROR("Invalid node pointer.");
		return;
	}

	lxb_status_t status = lxb_dom_node_text_content_set(node, text, text_len);
	if (status != LXB_STATUS_OK)
	{
		RING_API_ERROR("Failed to set inner text.");
		return;
	}

	RING_API_RETNUMBER(1);
}

RING_FUNC(ring_html_node_set_inner_html)
{
	if (RING_API_PARACOUNT != 2 || !RING_API_ISCPOINTER(1) || !RING_API_ISSTRING(2))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_dom_element_t *element = (lxb_dom_element_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);
	const lxb_char_t *html = (const lxb_char_t *)RING_API_GETSTRING(2);
	size_t html_len = (size_t)RING_API_GETSTRINGSIZE(2);

	if (element == NULL)
	{
		RING_API_ERROR("Invalid element pointer.");
		return;
	}

	lxb_html_element_t *result = lxb_html_element_inner_html_set((lxb_html_element_t *)element, html, html_len);
	if (result == NULL)
	{
		RING_API_ERROR("Failed to set inner HTML.");
		return;
	}

	RING_API_RETNUMBER(1);
}

RING_FUNC(ring_html_get_root)
{
	if (RING_API_PARACOUNT != 1 || !RING_API_ISCPOINTER(1))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_html_document_t *document = (lxb_html_document_t *)RING_API_GETCPOINTER(1, RING_HTML_DOC);
	if (document != NULL)
	{
		lxb_dom_element_t *root = lxb_dom_document_element(&document->dom_document);
		if (root != NULL)
		{
			RING_API_RETMANAGEDCPOINTER(root, RING_HTML_NODE, NULL);
		}
	}
}

RING_FUNC(ring_html_get_head)
{
	if (RING_API_PARACOUNT != 1 || !RING_API_ISCPOINTER(1))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_html_document_t *document = (lxb_html_document_t *)RING_API_GETCPOINTER(1, RING_HTML_DOC);
	if (document != NULL)
	{
		lxb_html_head_element_t *head = lxb_html_document_head_element(document);
		if (head != NULL)
		{
			RING_API_RETMANAGEDCPOINTER(head, RING_HTML_NODE, NULL);
		}
	}
}

RING_FUNC(ring_html_node_first_child)
{
	if (RING_API_PARACOUNT != 1 || !RING_API_ISCPOINTER(1))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_dom_node_t *node = (lxb_dom_node_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);
	if (node != NULL)
	{
		lxb_dom_node_t *child = node->first_child;

		while (child != NULL && child->type != LXB_DOM_NODE_TYPE_ELEMENT)
		{
			child = child->next;
		}
		if (child != NULL)
		{
			RING_API_RETMANAGEDCPOINTER(child, RING_HTML_NODE, NULL);
		}
	}
}

RING_FUNC(ring_html_node_last_child)
{
	if (RING_API_PARACOUNT != 1 || !RING_API_ISCPOINTER(1))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_dom_node_t *node = (lxb_dom_node_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);
	if (node != NULL)
	{
		lxb_dom_node_t *child = node->last_child;

		while (child != NULL && child->type != LXB_DOM_NODE_TYPE_ELEMENT)
		{
			child = child->prev;
		}
		if (child != NULL)
		{
			RING_API_RETMANAGEDCPOINTER(child, RING_HTML_NODE, NULL);
		}
	}
}

RING_FUNC(ring_html_node_inner_html)
{
	if (RING_API_PARACOUNT != 1 || !RING_API_ISCPOINTER(1))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_dom_node_t *node = (lxb_dom_node_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);
	if (node != NULL)
	{
		lexbor_str_t str = {0};
		lxb_status_t status;

		lxb_dom_node_t *child = node->first_child;
		while (child != NULL)
		{
			status = lxb_html_serialize_tree_str(child, &str);
			if (status != LXB_STATUS_OK)
			{
				lexbor_str_destroy(&str, node->owner_document->text, false);
				RING_API_ERROR("Failed to serialize inner HTML.");
				return;
			}
			child = child->next;
		}

		if (str.length > 0)
		{
			RING_API_RETSTRING2((const char *)lexbor_str_data(&str), (int)lexbor_str_length(&str));
			lexbor_str_destroy(&str, node->owner_document->text, false);
		}
		else
		{
			RING_API_RETSTRING("");
		}
	}
}

static bool resolve_root_node(void *pState, List *pList, lxb_dom_node_t **root_node, lxb_html_document_t **doc_ptr)
{
	*root_node = NULL;
	*doc_ptr = NULL;

	if (ring_vm_api_iscpointerlist(pState, pList))
	{
		const char *cType = ring_list_getstring(pList, 2);
		if (strcmp(cType, RING_HTML_DOC) == 0)
		{
			*doc_ptr = (lxb_html_document_t *)ring_list_getpointer(pList, 1);
			*root_node = lxb_dom_interface_node(*doc_ptr);
		}
		else if (strcmp(cType, RING_HTML_NODE) == 0)
		{
			*root_node = (lxb_dom_node_t *)ring_list_getpointer(pList, 1);
			*doc_ptr = (lxb_html_document_t *)((*root_node)->owner_document);
		}
	}

	return (*root_node != NULL && *doc_ptr != NULL);
}

static lxb_status_t collect_elements_by(lxb_dom_node_t *root_node, lxb_html_document_t *doc_ptr, bool by_class, const lxb_char_t *name, size_t name_len, lxb_dom_collection_t *collection)
{
	if (by_class)
	{
		return lxb_dom_node_by_class_name(root_node, collection, name, name_len);
	}
	return lxb_dom_node_by_tag_name(root_node, collection, name, name_len);
}

RING_FUNC(ring_html_by_id)
{
	if (RING_API_PARACOUNT != 2 || !RING_API_ISCPOINTER(1) || !RING_API_ISSTRING(2))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}

	lxb_dom_node_t *root_node = NULL;
	lxb_html_document_t *doc_ptr = NULL;
	if (!resolve_root_node(RING_API_STATE, RING_API_GETLIST(1), &root_node, &doc_ptr))
	{
		RING_API_ERROR("Invalid document or node pointer provided to getElementById().");
		return;
	}

	const lxb_char_t *name = (const lxb_char_t *)RING_API_GETSTRING(2);
	size_t name_len = (size_t)RING_API_GETSTRINGSIZE(2);

	lxb_dom_node_t *element = lxb_dom_node_by_id(root_node, name, name_len);
	if (element != NULL)
	{
		RING_API_RETMANAGEDCPOINTER(element, RING_HTML_NODE, NULL);
	}
}

RING_FUNC(ring_html_elements_by_tag_name)
{
	if (RING_API_PARACOUNT != 2 || !RING_API_ISCPOINTER(1) || !RING_API_ISSTRING(2))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}

	lxb_dom_node_t *root_node = NULL;
	lxb_html_document_t *doc_ptr = NULL;
	if (!resolve_root_node(RING_API_STATE, RING_API_GETLIST(1), &root_node, &doc_ptr))
	{
		RING_API_ERROR("Invalid document or node pointer provided to getElementsByTagName().");
		return;
	}

	const lxb_char_t *name = (const lxb_char_t *)RING_API_GETSTRING(2);
	size_t name_len = (size_t)RING_API_GETSTRINGSIZE(2);

	lxb_dom_collection_t *collection = lxb_dom_collection_make(&doc_ptr->dom_document, 16);
	collect_elements_by(root_node, doc_ptr, false, name, name_len, collection);

	List *pResultList = RING_API_NEWLIST;

	if (collection != NULL)
	{
		for (size_t i = 0; i < lxb_dom_collection_length(collection); i++)
		{
			lxb_dom_element_t *element = lxb_dom_collection_element(collection, i);
			List *pNodeList = ring_list_newlist_gc(RING_API_STATE, pResultList);

			ring_list_addcpointer_gc(RING_API_STATE, pNodeList, element, RING_HTML_NODE);
		}
	}

	lxb_dom_collection_destroy(collection, true);

	RING_API_RETLIST(pResultList);
}

RING_FUNC(ring_html_elements_by_class_name)
{
	if (RING_API_PARACOUNT != 2 || !RING_API_ISCPOINTER(1) || !RING_API_ISSTRING(2))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}

	lxb_dom_node_t *root_node = NULL;
	lxb_html_document_t *doc_ptr = NULL;
	if (!resolve_root_node(RING_API_STATE, RING_API_GETLIST(1), &root_node, &doc_ptr))
	{
		RING_API_ERROR("Invalid document or node pointer provided to getElementsByClassName().");
		return;
	}

	const lxb_char_t *name = (const lxb_char_t *)RING_API_GETSTRING(2);
	size_t name_len = (size_t)RING_API_GETSTRINGSIZE(2);

	lxb_dom_collection_t *collection = lxb_dom_collection_make(&doc_ptr->dom_document, 16);
	collect_elements_by(root_node, doc_ptr, true, name, name_len, collection);

	List *pResultList = RING_API_NEWLIST;

	if (collection != NULL)
	{
		for (size_t i = 0; i < lxb_dom_collection_length(collection); i++)
		{
			lxb_dom_element_t *element = lxb_dom_collection_element(collection, i);
			List *pNodeList = ring_list_newlist_gc(RING_API_STATE, pResultList);

			ring_list_addcpointer_gc(RING_API_STATE, pNodeList, element, RING_HTML_NODE);
		}
	}

	lxb_dom_collection_destroy(collection, true);

	RING_API_RETLIST(pResultList);
}

static lxb_status_t match_callback(lxb_dom_node_t *node, lxb_css_selector_specificity_t spec, void *ctx)
{
	(void)node;
	(void)spec;
	*(bool *)ctx = true;
	return LXB_STATUS_OK;
}

RING_FUNC(ring_html_node_matches)
{
	if (RING_API_PARACOUNT != 2 || !RING_API_ISCPOINTER(1) || !RING_API_ISSTRING(2))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}

	lxb_dom_node_t *node = (lxb_dom_node_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);
	if (node == NULL)
	{
		RING_API_ERROR("Invalid node pointer.");
		return;
	}

	const lxb_char_t *selector_str = (const lxb_char_t *)RING_API_GETSTRING(2);
	size_t selector_len = (size_t)RING_API_GETSTRINGSIZE(2);

	lxb_status_t status;
	lxb_css_parser_t *parser = lxb_css_parser_create();
	status = lxb_css_parser_init(parser, NULL);

	lxb_css_selector_list_t *list = lxb_css_selectors_parse(parser, selector_str, selector_len);
	if (list == NULL)
	{
		RING_API_ERROR("Failed to parse CSS selector.");
		lxb_css_parser_destroy(parser, true);
		return;
	}

	lxb_selectors_t *selectors = lxb_selectors_create();
	status = lxb_selectors_init(selectors);
	if (status != LXB_STATUS_OK)
	{
		RING_API_ERROR("Failed to init selectors object.");
		lxb_css_selector_list_destroy(list);
		lxb_css_parser_destroy(parser, true);
		lxb_selectors_destroy(selectors, true);
		return;
	}

	bool matched = false;
	status = lxb_selectors_match_node(selectors, node, list, match_callback, &matched);

	lxb_css_selector_list_destroy(list);
	lxb_selectors_destroy(selectors, true);
	lxb_css_parser_destroy(parser, true);

	if (status != LXB_STATUS_OK)
	{
		RING_API_ERROR("Failed to match CSS selector.");
		return;
	}

	RING_API_RETNUMBER(matched);
}

RING_FUNC(ring_html_node_clone)
{
	if (RING_API_PARACOUNT != 2 || !RING_API_ISCPOINTER(1) || !RING_API_ISNUMBER(2))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}

	lxb_dom_node_t *node = (lxb_dom_node_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);
	bool deep = (RING_API_GETNUMBER(2) != 0);

	if (node == NULL)
	{
		RING_API_ERROR("Invalid node pointer.");
		return;
	}

	lxb_dom_node_t *clone = lxb_dom_node_clone(node, deep);
	if (clone == NULL)
	{
		RING_API_ERROR("Failed to clone node.");
		return;
	}

	RING_API_RETMANAGEDCPOINTER(clone, RING_HTML_NODE, NULL);
}

RING_FUNC(ring_html_node_replace_child)
{
	if (RING_API_PARACOUNT != 3 || !RING_API_ISCPOINTER(1) || !RING_API_ISCPOINTER(2) || !RING_API_ISCPOINTER(3))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}

	lxb_dom_node_t *parent = (lxb_dom_node_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);
	lxb_dom_node_t *new_node = (lxb_dom_node_t *)RING_API_GETCPOINTER(2, RING_HTML_NODE);
	lxb_dom_node_t *old_child = (lxb_dom_node_t *)RING_API_GETCPOINTER(3, RING_HTML_NODE);

	if (parent == NULL || new_node == NULL || old_child == NULL)
	{
		RING_API_ERROR("Invalid node pointer.");
		return;
	}

	lxb_dom_exception_code_t code = lxb_dom_node_replace_child(parent, new_node, old_child);
	if (code != LXB_DOM_EXCEPTION_OK)
	{
		RING_API_ERROR("Failed to replace child node.");
		return;
	}

	RING_API_RETNUMBER(1);
}

RING_FUNC(ring_html_node_child_nodes)
{
	if (RING_API_PARACOUNT != 1 || !RING_API_ISCPOINTER(1))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_dom_node_t *node = (lxb_dom_node_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);
	List *pResultList = RING_API_NEWLIST;

	if (node != NULL)
	{
		lxb_dom_node_t *child = node->first_child;
		while (child != NULL)
		{
			List *pNodeList = ring_list_newlist_gc(RING_API_STATE, pResultList);

			ring_list_addcpointer_gc(RING_API_STATE, pNodeList, child, RING_HTML_NODE);
			child = child->next;
		}
	}
	RING_API_RETLIST(pResultList);
}

RING_FUNC(ring_html_node_type)
{
	if (RING_API_PARACOUNT != 1 || !RING_API_ISCPOINTER(1))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_dom_node_t *node = (lxb_dom_node_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);

	if (node != NULL)
	{
		RING_API_RETNUMBER(node->type);
	}
}

RING_FUNC(ring_html_node_name)
{
	if (RING_API_PARACOUNT != 1 || !RING_API_ISCPOINTER(1))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_dom_node_t *node = (lxb_dom_node_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);

	if (node != NULL)
	{
		size_t len;
		const lxb_char_t *name = lxb_dom_node_name(node, &len);
		if (name != NULL)
		{
			RING_API_RETSTRING2((const char *)name, (int)len);
		}
	}
}

RING_FUNC(ring_html_create_comment)
{
	if (RING_API_PARACOUNT != 2 || !RING_API_ISCPOINTER(1) || !RING_API_ISSTRING(2))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_html_document_t *document = (lxb_html_document_t *)RING_API_GETCPOINTER(1, RING_HTML_DOC);
	const lxb_char_t *data = (const lxb_char_t *)RING_API_GETSTRING(2);
	size_t data_len = (size_t)RING_API_GETSTRINGSIZE(2);

	if (document == NULL)
	{
		RING_API_ERROR("Invalid document pointer.");
		return;
	}

	lxb_dom_comment_t *comment = lxb_dom_document_create_comment(&document->dom_document, data, data_len);
	if (comment == NULL)
	{
		RING_API_ERROR("Failed to create comment node.");
		return;
	}

	RING_API_RETMANAGEDCPOINTER(comment, RING_HTML_NODE, NULL);
}

RING_FUNC(ring_html_create_document_fragment)
{
	if (RING_API_PARACOUNT != 1 || !RING_API_ISCPOINTER(1))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	lxb_html_document_t *document = (lxb_html_document_t *)RING_API_GETCPOINTER(1, RING_HTML_DOC);

	if (document == NULL)
	{
		RING_API_ERROR("Invalid document pointer.");
		return;
	}

	lxb_dom_document_fragment_t *fragment = lxb_dom_document_create_document_fragment(&document->dom_document);
	if (fragment == NULL)
	{
		RING_API_ERROR("Failed to create document fragment.");
		return;
	}

	RING_API_RETMANAGEDCPOINTER(fragment, RING_HTML_NODE, NULL);
}

RING_FUNC(ring_html_parse_fragment)
{
	if (RING_API_PARACOUNT != 3 || !RING_API_ISCPOINTER(1) || !RING_API_ISSTRING(2) || !RING_API_ISSTRING(3))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}

	lxb_html_document_t *document = (lxb_html_document_t *)RING_API_GETCPOINTER(1, RING_HTML_DOC);
	const lxb_char_t *html = (const lxb_char_t *)RING_API_GETSTRING(2);
	size_t html_len = (size_t)RING_API_GETSTRINGSIZE(2);
	const lxb_char_t *context = (const lxb_char_t *)RING_API_GETSTRING(3);
	size_t context_len = (size_t)RING_API_GETSTRINGSIZE(3);

	if (document == NULL)
	{
		RING_API_ERROR("Invalid document pointer.");
		return;
	}

	lxb_tag_id_t tag_id = lxb_tag_id_by_name(document->dom_document.tags, context, context_len);
	if (tag_id == LXB_TAG__UNDEF)
	{
		tag_id = LXB_TAG_DIV;
	}

	lxb_html_parser_t *parser = lxb_html_parser_create();
	if (parser == NULL || lxb_html_parser_init(parser) != LXB_STATUS_OK)
	{
		if (parser != NULL)
		{
			lxb_html_parser_destroy(parser);
		}
		RING_API_ERROR("Failed to create HTML parser.");
		return;
	}

	lxb_dom_node_t *root = lxb_html_parse_fragment_by_tag_id(parser, document, tag_id, LXB_NS_HTML, html, html_len);

	lxb_html_parser_destroy(parser);

	if (root == NULL)
	{
		RING_API_ERROR("Failed to parse HTML fragment.");
		return;
	}

	RING_API_RETMANAGEDCPOINTER(root, RING_HTML_NODE, NULL);
}

RING_FUNC(ring_html_node_serialize_ext)
{
	if (RING_API_PARACOUNT != 4 || !RING_API_ISCPOINTER(1) || !RING_API_ISNUMBER(2) || !RING_API_ISSTRING(3) || !RING_API_ISNUMBER(4))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}

	lxb_dom_node_t *node = (lxb_dom_node_t *)RING_API_GETCPOINTER(1, RING_HTML_NODE);
	lxb_html_serialize_ext_opt_t opt = (lxb_html_serialize_ext_opt_t)RING_API_GETNUMBER(2);
	const lxb_char_t *indent_data = (const lxb_char_t *)RING_API_GETSTRING(3);
	size_t indent_len = (size_t)RING_API_GETSTRINGSIZE(3);
	bool with_current = (RING_API_GETNUMBER(4) != 0);

	if (node == NULL)
	{
		RING_API_ERROR("Invalid node pointer.");
		return;
	}

	lexbor_str_t indent;
	indent.data = (lxb_char_t *)indent_data;
	indent.length = indent_len;

	lexbor_str_t str = {0};
	lxb_status_t status = lxb_html_serialize_ext_tree_str(node, &str, opt, &indent, with_current);
	if (status != LXB_STATUS_OK)
	{
		RING_API_ERROR("Failed to serialize node.");
		return;
	}

	RING_API_RETSTRING2((const char *)lexbor_str_data(&str), (int)lexbor_str_length(&str));
	lexbor_str_destroy(&str, node->owner_document->text, false);
}

typedef struct
{
	lxb_html_parser_t *parser;
	lxb_html_document_t *doc;
	bool finished;
}
ring_html_parser_t;

void free_html_parser(void *pState, void *pWrapped)
{
	(void)pState;
	ring_html_parser_t *wrapped = (ring_html_parser_t *)pWrapped;

	if (wrapped != NULL)
	{
		if (wrapped->parser != NULL)
		{
			lxb_html_parser_destroy(wrapped->parser);
		}
		lexbor_free(wrapped);
	}
}

RING_FUNC(ring_html_parser_create)
{
	if (RING_API_PARACOUNT != 1 || !RING_API_ISNUMBER(1))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}
	bool scripting = (RING_API_GETNUMBER(1) != 0);

	ring_html_parser_t *wrapped = (ring_html_parser_t *)lexbor_calloc(1, sizeof(ring_html_parser_t));
	if (wrapped == NULL)
	{
		RING_API_ERROR("Failed to create HTML parser.");
		return;
	}

	wrapped->parser = lxb_html_parser_create();
	if (wrapped->parser == NULL || lxb_html_parser_init(wrapped->parser) != LXB_STATUS_OK)
	{
		free_html_parser(RING_API_STATE, wrapped);
		RING_API_ERROR("Failed to create HTML parser.");
		return;
	}

	lxb_html_parser_scripting_set(wrapped->parser, scripting);

	wrapped->doc = lxb_html_parse_chunk_begin(wrapped->parser);
	if (wrapped->doc == NULL)
	{
		free_html_parser(RING_API_STATE, wrapped);
		RING_API_ERROR("Failed to begin HTML parsing.");
		return;
	}

	wrapped->finished = false;

	RING_API_RETMANAGEDCPOINTER(wrapped, RING_HTML_PARSER, free_html_parser);
}

RING_FUNC(ring_html_parser_feed)
{
	if (RING_API_PARACOUNT != 2 || !RING_API_ISCPOINTER(1) || !RING_API_ISSTRING(2))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}

	ring_html_parser_t *wrapped = (ring_html_parser_t *)RING_API_GETCPOINTER(1, RING_HTML_PARSER);
	const lxb_char_t *chunk = (const lxb_char_t *)RING_API_GETSTRING(2);
	size_t chunk_len = (size_t)RING_API_GETSTRINGSIZE(2);

	if (wrapped == NULL || wrapped->parser == NULL || wrapped->finished)
	{
		RING_API_ERROR("Invalid or finished HTML parser.");
		return;
	}

	lxb_status_t status = lxb_html_parse_chunk_process(wrapped->parser, chunk, chunk_len);
	if (status != LXB_STATUS_OK)
	{
		RING_API_ERROR("Failed to process HTML chunk.");
		return;
	}

	RING_API_RETNUMBER(1);
}

RING_FUNC(ring_html_parser_finish)
{
	if (RING_API_PARACOUNT != 1 || !RING_API_ISCPOINTER(1))
	{
		RING_API_ERROR(RING_API_BADPARATYPE);
		return;
	}

	ring_html_parser_t *wrapped = (ring_html_parser_t *)RING_API_GETCPOINTER(1, RING_HTML_PARSER);

	if (wrapped == NULL || wrapped->parser == NULL || wrapped->finished)
	{
		RING_API_ERROR("Invalid or finished HTML parser.");
		return;
	}

	lxb_status_t status = lxb_html_parse_chunk_end(wrapped->parser);
	if (status != LXB_STATUS_OK)
	{
		RING_API_ERROR("Failed to finish HTML parsing.");
		return;
	}

	wrapped->finished = true;

	lxb_html_document_t *document = wrapped->doc;
	wrapped->doc = NULL;

	RING_API_RETMANAGEDCPOINTER(document, RING_HTML_DOC, free_html_doc);
}

RING_LIBINIT
{
	RING_API_REGISTER("html_parse", ring_html_parse);
	RING_API_REGISTER("html_get_body", ring_html_get_body);
	RING_API_REGISTER("html_find", ring_html_find);
	RING_API_REGISTER("html_find_attr", ring_html_find_attr);
	RING_API_REGISTER("html_node_text", ring_html_node_text);
	RING_API_REGISTER("html_node_html", ring_html_node_html);
	RING_API_REGISTER("html_node_tag", ring_html_node_tag);
	RING_API_REGISTER("html_node_attr", ring_html_node_attr);

	RING_API_REGISTER("html_node_parent", ring_html_node_parent);
	RING_API_REGISTER("html_node_next_sibling", ring_html_node_next_sibling);
	RING_API_REGISTER("html_node_prev_sibling", ring_html_node_prev_sibling);
	RING_API_REGISTER("html_node_children", ring_html_node_children);
	RING_API_REGISTER("html_node_has_attr", ring_html_node_has_attr);

	RING_API_REGISTER("html_create_element", ring_html_create_element);
	RING_API_REGISTER("html_create_text_node", ring_html_create_text_node);
	RING_API_REGISTER("html_node_append_child", ring_html_node_append_child);
	RING_API_REGISTER("html_node_insert_before", ring_html_node_insert_before);
	RING_API_REGISTER("html_node_insert_after", ring_html_node_insert_after);
	RING_API_REGISTER("html_node_remove", ring_html_node_remove);

	RING_API_REGISTER("html_node_set_attr", ring_html_node_set_attr);
	RING_API_REGISTER("html_node_remove_attr", ring_html_node_remove_attr);
	RING_API_REGISTER("html_node_get_all_attrs", ring_html_node_get_all_attrs);

	RING_API_REGISTER("html_node_set_inner_text", ring_html_node_set_inner_text);
	RING_API_REGISTER("html_node_set_inner_html", ring_html_node_set_inner_html);

	RING_API_REGISTER("html_get_root", ring_html_get_root);
	RING_API_REGISTER("html_get_head", ring_html_get_head);

	RING_API_REGISTER("html_node_first_child", ring_html_node_first_child);
	RING_API_REGISTER("html_node_last_child", ring_html_node_last_child);

	RING_API_REGISTER("html_node_inner_html", ring_html_node_inner_html);

	RING_API_REGISTER("html_by_id", ring_html_by_id);
	RING_API_REGISTER("html_elements_by_tag_name", ring_html_elements_by_tag_name);
	RING_API_REGISTER("html_elements_by_class_name", ring_html_elements_by_class_name);
	RING_API_REGISTER("html_node_matches", ring_html_node_matches);
	RING_API_REGISTER("html_node_clone", ring_html_node_clone);
	RING_API_REGISTER("html_node_replace_child", ring_html_node_replace_child);
	RING_API_REGISTER("html_node_child_nodes", ring_html_node_child_nodes);
	RING_API_REGISTER("html_node_type", ring_html_node_type);
	RING_API_REGISTER("html_node_name", ring_html_node_name);
	RING_API_REGISTER("html_create_comment", ring_html_create_comment);
	RING_API_REGISTER("html_create_document_fragment", ring_html_create_document_fragment);

	RING_API_REGISTER("html_parse_bytes", ring_html_parse_bytes);
	RING_API_REGISTER("html_detect_encoding", ring_html_detect_encoding);
	RING_API_REGISTER("html_parse_fragment", ring_html_parse_fragment);
	RING_API_REGISTER("html_node_serialize_ext", ring_html_node_serialize_ext);
	RING_API_REGISTER("html_parser_create", ring_html_parser_create);
	RING_API_REGISTER("html_parser_feed", ring_html_parser_feed);
	RING_API_REGISTER("html_parser_finish", ring_html_parser_finish);
}