/*
 * Direct2D SVG documents
 *
 * Copyright 2026 wine-ai contributors
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include "d2d1_private.h"
#include "xmllite.h"
#include <wctype.h>

WINE_DEFAULT_DEBUG_CHANNEL(d2d);

/* Attribute values are kept in their SVG text form; the typed getters and setters convert. */
struct d2d_svg_attribute_value
{
    WCHAR *name;
    WCHAR *value;
};

struct d2d_svg_element
{
    ID2D1SvgElement ID2D1SvgElement_iface;
    LONG refcount;

    ID2D1Factory *factory;
    struct d2d_svg_document *document;  /* Not referenced; cleared when the document is destroyed. */
    struct list document_entry;
    struct d2d_svg_element *parent;     /* Not referenced; the parent references its children. */
    struct list parent_entry;
    struct list children;

    WCHAR *tag_name;                    /* Empty for text content elements. */
    WCHAR *text;
    struct d2d_svg_attribute_value *attributes;
    size_t attribute_count;
    size_t attributes_size;
};

struct d2d_svg_document
{
    ID2D1SvgDocument ID2D1SvgDocument_iface;
    LONG refcount;

    ID2D1Factory *factory;
    D2D1_SIZE_F viewport_size;
    struct d2d_svg_element *root;
    struct list elements;
};

static const ID2D1SvgElementVtbl d2d_svg_element_vtbl;
static const ID2D1SvgDocumentVtbl d2d_svg_document_vtbl;

static inline struct d2d_svg_element *impl_from_ID2D1SvgElement(ID2D1SvgElement *iface)
{
    return CONTAINING_RECORD(iface, struct d2d_svg_element, ID2D1SvgElement_iface);
}

static struct d2d_svg_element *unsafe_impl_from_ID2D1SvgElement(ID2D1SvgElement *iface)
{
    if (!iface || iface->lpVtbl != &d2d_svg_element_vtbl)
        return NULL;
    return impl_from_ID2D1SvgElement(iface);
}

static inline struct d2d_svg_document *impl_from_ID2D1SvgDocument(ID2D1SvgDocument *iface)
{
    return CONTAINING_RECORD(iface, struct d2d_svg_document, ID2D1SvgDocument_iface);
}

static HRESULT d2d_svg_copy_string(const WCHAR *source, WCHAR *buffer, UINT32 buffer_count)
{
    if (!buffer || wcslen(source) >= buffer_count)
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    wcscpy(buffer, source);
    return S_OK;
}

/* Value parsing. */

static void d2d_svg_skip_separators(const WCHAR **string)
{
    while (iswspace(**string) || **string == ',')
        ++*string;
}

static BOOL d2d_svg_parse_number(const WCHAR **string, float *number)
{
    WCHAR *end;

    d2d_svg_skip_separators(string);
    *number = wcstof(*string, &end);
    if (end == *string)
        return FALSE;
    *string = end;
    return TRUE;
}

/* Arc flags may be written without separators, as in "a1 1 0 01 2 2". */
static BOOL d2d_svg_parse_flag(const WCHAR **string, float *flag)
{
    d2d_svg_skip_separators(string);
    if (**string != '0' && **string != '1')
        return FALSE;
    *flag = *(*string)++ - '0';
    return TRUE;
}

static BOOL d2d_svg_is_empty(const WCHAR *string)
{
    while (iswspace(*string))
        ++string;
    return !*string;
}

/* Converts a length to user units; percentages are relative to reference. */
static BOOL d2d_svg_parse_length(const WCHAR *string, float reference, float *length)
{
    static const struct { const WCHAR *unit; float user_units; } units[] =
    {
        {L"px", 1.0f}, {L"pt", 96.0f / 72.0f}, {L"pc", 16.0f},
        {L"in", 96.0f}, {L"cm", 96.0f / 2.54f}, {L"mm", 96.0f / 25.4f},
    };
    unsigned int i;

    if (!d2d_svg_parse_number(&string, length))
        return FALSE;
    if (*string == '%')
    {
        *length *= reference / 100.0f;
        return d2d_svg_is_empty(string + 1);
    }
    for (i = 0; i < ARRAY_SIZE(units); ++i)
    {
        if (!wcsncmp(string, units[i].unit, 2))
        {
            *length *= units[i].user_units;
            return d2d_svg_is_empty(string + 2);
        }
    }
    return d2d_svg_is_empty(string);
}

static BOOL d2d_svg_parse_color(const WCHAR *string, D2D1_COLOR_F *color)
{
    /* shortcut: only the basic CSS colour names; add the extended ones if an application needs them. */
    static const struct { const WCHAR *name; unsigned int rgb; } names[] =
    {
        {L"black", 0x000000}, {L"silver", 0xc0c0c0}, {L"gray", 0x808080}, {L"grey", 0x808080},
        {L"white", 0xffffff}, {L"maroon", 0x800000}, {L"red", 0xff0000}, {L"purple", 0x800080},
        {L"fuchsia", 0xff00ff}, {L"green", 0x008000}, {L"lime", 0x00ff00}, {L"olive", 0x808000},
        {L"yellow", 0xffff00}, {L"navy", 0x000080}, {L"blue", 0x0000ff}, {L"teal", 0x008080},
        {L"aqua", 0x00ffff}, {L"orange", 0xffa500},
    };
    unsigned int rgb, i;
    float channels[3];
    size_t length;
    WCHAR *end;

    while (iswspace(*string))
        ++string;
    color->a = 1.0f;

    if (*string == '#')
    {
        rgb = wcstoul(string + 1, &end, 16);
        length = end - (string + 1);
        if (!d2d_svg_is_empty(end) || (length != 3 && length != 6))
            return FALSE;
        if (length == 3)
            rgb = (rgb & 0xf00) * 0x1100 + (rgb & 0x0f0) * 0x110 + (rgb & 0x00f) * 0x11;
    }
    else if (!wcsncmp(string, L"rgb(", 4))
    {
        string += 4;
        for (i = 0, rgb = 0; i < 3; ++i)
        {
            if (!d2d_svg_parse_number(&string, &channels[i]))
                return FALSE;
            if (*string == '%')
            {
                channels[i] *= 2.55f;
                ++string;
            }
            rgb = (rgb << 8) | (unsigned int)min(max(channels[i] + 0.5f, 0.0f), 255.0f);
        }
        d2d_svg_skip_separators(&string);
        if (*string != ')')
            return FALSE;
    }
    else if (!wcsncmp(string, L"transparent", 11) && d2d_svg_is_empty(string + 11))
    {
        color->r = color->g = color->b = color->a = 0.0f;
        return TRUE;
    }
    else
    {
        for (i = 0; i < ARRAY_SIZE(names); ++i)
        {
            length = wcslen(names[i].name);
            if (!wcsnicmp(string, names[i].name, length) && d2d_svg_is_empty(string + length))
                break;
        }
        if (i == ARRAY_SIZE(names))
            return FALSE;
        rgb = names[i].rgb;
    }

    color->r = ((rgb >> 16) & 0xff) / 255.0f;
    color->g = ((rgb >> 8) & 0xff) / 255.0f;
    color->b = (rgb & 0xff) / 255.0f;
    return TRUE;
}

/* Parses a transform list such as "translate(4 2) rotate(45)". */
static BOOL d2d_svg_parse_transform(const WCHAR *string, D2D1_MATRIX_3X2_F *transform)
{
    static const D2D1_MATRIX_3X2_F identity = {{{1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f}}};
    D2D1_MATRIX_3X2_F operation;
    unsigned int count;
    float values[6];
    WCHAR name[16];
    size_t length;

    *transform = identity;
    for (;;)
    {
        d2d_svg_skip_separators(&string);
        if (!*string)
            return TRUE;
        for (length = 0; iswalpha(string[length]) && length < ARRAY_SIZE(name) - 1; ++length)
            name[length] = string[length];
        name[length] = 0;
        string += length;
        while (iswspace(*string))
            ++string;
        if (*string++ != '(')
            return FALSE;
        for (count = 0; count < ARRAY_SIZE(values) && d2d_svg_parse_number(&string, &values[count]); ++count);
        d2d_svg_skip_separators(&string);
        if (*string++ != ')')
            return FALSE;

        operation = identity;
        if (!wcscmp(name, L"matrix") && count == 6)
            memcpy(&operation, values, sizeof(values));
        else if (!wcscmp(name, L"translate") && (count == 1 || count == 2))
        {
            operation._31 = values[0];
            operation._32 = count == 2 ? values[1] : 0.0f;
        }
        else if (!wcscmp(name, L"scale") && (count == 1 || count == 2))
        {
            operation._11 = values[0];
            operation._22 = count == 2 ? values[1] : values[0];
        }
        else if (!wcscmp(name, L"rotate") && (count == 1 || count == 3))
        {
            float angle = values[0] * (float)M_PI / 180.0f, centre_x = 0.0f, centre_y = 0.0f;

            if (count == 3)
            {
                centre_x = values[1];
                centre_y = values[2];
            }
            operation._11 = operation._22 = cosf(angle);
            operation._12 = sinf(angle);
            operation._21 = -operation._12;
            operation._31 = centre_x - centre_x * operation._11 - centre_y * operation._21;
            operation._32 = centre_y - centre_x * operation._12 - centre_y * operation._22;
        }
        else if (!wcscmp(name, L"skewX") && count == 1)
            operation._21 = tanf(values[0] * (float)M_PI / 180.0f);
        else if (!wcscmp(name, L"skewY") && count == 1)
            operation._12 = tanf(values[0] * (float)M_PI / 180.0f);
        else
            return FALSE;

        /* The rightmost transform applies first. */
        d2d_matrix_multiply(&operation, transform);
        *transform = operation;
    }
}

static const WCHAR *d2d_svg_aspect_align_names[] =
{
    L"none", L"xMinYMin", L"xMidYMin", L"xMaxYMin", L"xMinYMid",
    L"xMidYMid", L"xMaxYMid", L"xMinYMax", L"xMidYMax", L"xMaxYMax",
};

static BOOL d2d_svg_parse_preserve_aspect_ratio(const WCHAR *string, D2D1_SVG_PRESERVE_ASPECT_RATIO *aspect)
{
    size_t length = 0;
    unsigned int i;

    while (iswspace(*string))
        ++string;
    if ((aspect->defer = !wcsncmp(string, L"defer", 5)))
        for (string += 5; iswspace(*string); ++string);
    for (i = 0; i < ARRAY_SIZE(d2d_svg_aspect_align_names); ++i)
    {
        length = wcslen(d2d_svg_aspect_align_names[i]);
        if (!wcsncmp(string, d2d_svg_aspect_align_names[i], length))
            break;
    }
    if (i == ARRAY_SIZE(d2d_svg_aspect_align_names))
        return FALSE;
    aspect->align = i;
    for (string += length; iswspace(*string); ++string);
    aspect->meetOrSlice = D2D1_SVG_ASPECT_SCALING_MEET;
    if (!wcsncmp(string, L"slice", 5))
        aspect->meetOrSlice = D2D1_SVG_ASPECT_SCALING_SLICE;
    else if (wcsncmp(string, L"meet", 4) && *string)
        return FALSE;
    return TRUE;
}

static BOOL d2d_svg_parse_viewbox(const WCHAR *string, D2D1_SVG_VIEWBOX *viewbox)
{
    return d2d_svg_parse_number(&string, &viewbox->x) && d2d_svg_parse_number(&string, &viewbox->y)
            && d2d_svg_parse_number(&string, &viewbox->width) && d2d_svg_parse_number(&string, &viewbox->height)
            && viewbox->width >= 0.0f && viewbox->height >= 0.0f;
}

/* Keywords of the enumeration typed attributes. */
static const struct
{
    D2D1_SVG_ATTRIBUTE_POD_TYPE type;
    const WCHAR *keyword;
    UINT32 value;
}
d2d_svg_keywords[] =
{
    {D2D1_SVG_ATTRIBUTE_POD_TYPE_FILL_MODE, L"nonzero", D2D1_FILL_MODE_WINDING},
    {D2D1_SVG_ATTRIBUTE_POD_TYPE_FILL_MODE, L"evenodd", D2D1_FILL_MODE_ALTERNATE},
    {D2D1_SVG_ATTRIBUTE_POD_TYPE_DISPLAY, L"inline", D2D1_SVG_DISPLAY_INLINE},
    {D2D1_SVG_ATTRIBUTE_POD_TYPE_DISPLAY, L"none", D2D1_SVG_DISPLAY_NONE},
    {D2D1_SVG_ATTRIBUTE_POD_TYPE_OVERFLOW, L"visible", D2D1_SVG_OVERFLOW_VISIBLE},
    {D2D1_SVG_ATTRIBUTE_POD_TYPE_OVERFLOW, L"hidden", D2D1_SVG_OVERFLOW_HIDDEN},
    {D2D1_SVG_ATTRIBUTE_POD_TYPE_LINE_CAP, L"butt", D2D1_SVG_LINE_CAP_BUTT},
    {D2D1_SVG_ATTRIBUTE_POD_TYPE_LINE_CAP, L"square", D2D1_SVG_LINE_CAP_SQUARE},
    {D2D1_SVG_ATTRIBUTE_POD_TYPE_LINE_CAP, L"round", D2D1_SVG_LINE_CAP_ROUND},
    {D2D1_SVG_ATTRIBUTE_POD_TYPE_LINE_JOIN, L"bevel", D2D1_SVG_LINE_JOIN_BEVEL},
    {D2D1_SVG_ATTRIBUTE_POD_TYPE_LINE_JOIN, L"miter", D2D1_SVG_LINE_JOIN_MITER},
    {D2D1_SVG_ATTRIBUTE_POD_TYPE_LINE_JOIN, L"round", D2D1_SVG_LINE_JOIN_ROUND},
    {D2D1_SVG_ATTRIBUTE_POD_TYPE_VISIBILITY, L"visible", D2D1_SVG_VISIBILITY_VISIBLE},
    {D2D1_SVG_ATTRIBUTE_POD_TYPE_VISIBILITY, L"hidden", D2D1_SVG_VISIBILITY_HIDDEN},
    {D2D1_SVG_ATTRIBUTE_POD_TYPE_UNIT_TYPE, L"userSpaceOnUse", D2D1_SVG_UNIT_TYPE_USER_SPACE_ON_USE},
    {D2D1_SVG_ATTRIBUTE_POD_TYPE_UNIT_TYPE, L"objectBoundingBox", D2D1_SVG_UNIT_TYPE_OBJECT_BOUNDING_BOX},
    {D2D1_SVG_ATTRIBUTE_POD_TYPE_EXTEND_MODE, L"pad", D2D1_EXTEND_MODE_CLAMP},
    {D2D1_SVG_ATTRIBUTE_POD_TYPE_EXTEND_MODE, L"reflect", D2D1_EXTEND_MODE_MIRROR},
    {D2D1_SVG_ATTRIBUTE_POD_TYPE_EXTEND_MODE, L"repeat", D2D1_EXTEND_MODE_WRAP},
};

static BOOL d2d_svg_parse_keyword(D2D1_SVG_ATTRIBUTE_POD_TYPE type, const WCHAR *string, UINT32 *value)
{
    unsigned int i;

    while (iswspace(*string))
        ++string;
    for (i = 0; i < ARRAY_SIZE(d2d_svg_keywords); ++i)
    {
        size_t length = wcslen(d2d_svg_keywords[i].keyword);

        if (d2d_svg_keywords[i].type == type && !wcsncmp(string, d2d_svg_keywords[i].keyword, length)
                && d2d_svg_is_empty(string + length))
        {
            *value = d2d_svg_keywords[i].value;
            return TRUE;
        }
    }
    return FALSE;
}

static UINT32 d2d_svg_pod_size(D2D1_SVG_ATTRIBUTE_POD_TYPE type)
{
    switch (type)
    {
        case D2D1_SVG_ATTRIBUTE_POD_TYPE_FLOAT: return sizeof(float);
        case D2D1_SVG_ATTRIBUTE_POD_TYPE_COLOR: return sizeof(D2D1_COLOR_F);
        case D2D1_SVG_ATTRIBUTE_POD_TYPE_MATRIX: return sizeof(D2D1_MATRIX_3X2_F);
        case D2D1_SVG_ATTRIBUTE_POD_TYPE_PRESERVE_ASPECT_RATIO: return sizeof(D2D1_SVG_PRESERVE_ASPECT_RATIO);
        case D2D1_SVG_ATTRIBUTE_POD_TYPE_VIEWBOX: return sizeof(D2D1_SVG_VIEWBOX);
        case D2D1_SVG_ATTRIBUTE_POD_TYPE_LENGTH: return sizeof(D2D1_SVG_LENGTH);
        case D2D1_SVG_ATTRIBUTE_POD_TYPE_FILL_MODE:
        case D2D1_SVG_ATTRIBUTE_POD_TYPE_DISPLAY:
        case D2D1_SVG_ATTRIBUTE_POD_TYPE_OVERFLOW:
        case D2D1_SVG_ATTRIBUTE_POD_TYPE_LINE_CAP:
        case D2D1_SVG_ATTRIBUTE_POD_TYPE_LINE_JOIN:
        case D2D1_SVG_ATTRIBUTE_POD_TYPE_VISIBILITY:
        case D2D1_SVG_ATTRIBUTE_POD_TYPE_UNIT_TYPE:
        case D2D1_SVG_ATTRIBUTE_POD_TYPE_EXTEND_MODE: return sizeof(UINT32);
        default: return 0;
    }
}

static BOOL d2d_svg_parse_pod(D2D1_SVG_ATTRIBUTE_POD_TYPE type, const WCHAR *string, void *value)
{
    D2D1_SVG_LENGTH *length = value;

    switch (type)
    {
        case D2D1_SVG_ATTRIBUTE_POD_TYPE_FLOAT:
            return d2d_svg_parse_length(string, 0.0f, value);
        case D2D1_SVG_ATTRIBUTE_POD_TYPE_COLOR:
            return d2d_svg_parse_color(string, value);
        case D2D1_SVG_ATTRIBUTE_POD_TYPE_MATRIX:
            return d2d_svg_parse_transform(string, value);
        case D2D1_SVG_ATTRIBUTE_POD_TYPE_PRESERVE_ASPECT_RATIO:
            return d2d_svg_parse_preserve_aspect_ratio(string, value);
        case D2D1_SVG_ATTRIBUTE_POD_TYPE_VIEWBOX:
            return d2d_svg_parse_viewbox(string, value);
        case D2D1_SVG_ATTRIBUTE_POD_TYPE_LENGTH:
            length->units = wcschr(string, '%') ? D2D1_SVG_LENGTH_UNITS_PERCENTAGE : D2D1_SVG_LENGTH_UNITS_NUMBER;
            return d2d_svg_parse_length(string, 100.0f, &length->value);
        default:
            return d2d_svg_parse_keyword(type, string, value);
    }
}

static BOOL d2d_svg_format_pod(D2D1_SVG_ATTRIBUTE_POD_TYPE type, const void *value, WCHAR *string, size_t size)
{
    const D2D1_SVG_PRESERVE_ASPECT_RATIO *aspect = value;
    const D2D1_SVG_VIEWBOX *viewbox = value;
    const D2D1_MATRIX_3X2_F *matrix = value;
    const D2D1_SVG_LENGTH *length = value;
    const D2D1_COLOR_F *color = value;
    unsigned int i;

    switch (type)
    {
        case D2D1_SVG_ATTRIBUTE_POD_TYPE_FLOAT:
            swprintf(string, size, L"%g", *(const float *)value);
            return TRUE;
        case D2D1_SVG_ATTRIBUTE_POD_TYPE_COLOR:
            swprintf(string, size, L"#%02x%02x%02x", (unsigned int)(color->r * 255.0f + 0.5f),
                    (unsigned int)(color->g * 255.0f + 0.5f), (unsigned int)(color->b * 255.0f + 0.5f));
            return TRUE;
        case D2D1_SVG_ATTRIBUTE_POD_TYPE_MATRIX:
            swprintf(string, size, L"matrix(%g %g %g %g %g %g)", matrix->_11, matrix->_12,
                    matrix->_21, matrix->_22, matrix->_31, matrix->_32);
            return TRUE;
        case D2D1_SVG_ATTRIBUTE_POD_TYPE_PRESERVE_ASPECT_RATIO:
            if (aspect->align >= ARRAY_SIZE(d2d_svg_aspect_align_names))
                return FALSE;
            swprintf(string, size, L"%s%s %s", aspect->defer ? L"defer " : L"",
                    d2d_svg_aspect_align_names[aspect->align],
                    aspect->meetOrSlice == D2D1_SVG_ASPECT_SCALING_SLICE ? L"slice" : L"meet");
            return TRUE;
        case D2D1_SVG_ATTRIBUTE_POD_TYPE_VIEWBOX:
            swprintf(string, size, L"%g %g %g %g", viewbox->x, viewbox->y, viewbox->width, viewbox->height);
            return TRUE;
        case D2D1_SVG_ATTRIBUTE_POD_TYPE_LENGTH:
            swprintf(string, size, length->units == D2D1_SVG_LENGTH_UNITS_PERCENTAGE ? L"%g%%" : L"%g",
                    length->value);
            return TRUE;
        default:
            for (i = 0; i < ARRAY_SIZE(d2d_svg_keywords); ++i)
            {
                if (d2d_svg_keywords[i].type == type && d2d_svg_keywords[i].value == *(const UINT32 *)value)
                {
                    wcscpy(string, d2d_svg_keywords[i].keyword);
                    return TRUE;
                }
            }
            return FALSE;
    }
}

/* Elements. */

static struct d2d_svg_attribute_value *d2d_svg_element_find_attribute(const struct d2d_svg_element *element,
        const WCHAR *name)
{
    size_t i;

    for (i = 0; i < element->attribute_count; ++i)
    {
        if (!wcscmp(element->attributes[i].name, name))
            return &element->attributes[i];
    }
    return NULL;
}

static const WCHAR *d2d_svg_element_get_attribute(const struct d2d_svg_element *element, const WCHAR *name)
{
    struct d2d_svg_attribute_value *attribute = d2d_svg_element_find_attribute(element, name);

    return attribute ? attribute->value : NULL;
}

static HRESULT d2d_svg_element_set_attribute(struct d2d_svg_element *element, const WCHAR *name, const WCHAR *value)
{
    struct d2d_svg_attribute_value *attribute;
    WCHAR *copy;

    if (!name || !*name || !value)
        return E_INVALIDARG;
    if (!(copy = wcsdup(value)))
        return E_OUTOFMEMORY;
    if ((attribute = d2d_svg_element_find_attribute(element, name)))
    {
        free(attribute->value);
        attribute->value = copy;
        return S_OK;
    }
    if (!d2d_array_reserve((void **)&element->attributes, &element->attributes_size,
            element->attribute_count + 1, sizeof(*element->attributes))
            || !(element->attributes[element->attribute_count].name = wcsdup(name)))
    {
        free(copy);
        return E_OUTOFMEMORY;
    }
    element->attributes[element->attribute_count++].value = copy;
    return S_OK;
}

/* Presentation properties may also come from the style attribute, which takes precedence. */
static BOOL d2d_svg_element_get_property(const struct d2d_svg_element *element, const WCHAR *name,
        WCHAR *buffer, size_t buffer_count)
{
    const WCHAR *style = d2d_svg_element_get_attribute(element, L"style"), *value = NULL, *end;
    size_t name_length = wcslen(name), length = 0;

    for (; style && *style; style = *end ? end + 1 : end)
    {
        if (!(end = wcschr(style, ';')))
            end = style + wcslen(style);
        while (iswspace(*style))
            ++style;
        if (!wcsncmp(style, name, name_length))
        {
            const WCHAR *colon = style + name_length;

            while (iswspace(*colon))
                ++colon;
            if (*colon == ':' && colon < end)
            {
                value = colon + 1;
                length = end - value;
                break;
            }
        }
    }
    if (!value && (value = d2d_svg_element_get_attribute(element, name)))
        length = wcslen(value);
    if (!value)
        return FALSE;

    while (length && iswspace(*value))
    {
        ++value;
        --length;
    }
    while (length && iswspace(value[length - 1]))
        --length;
    length = min(length, buffer_count - 1);
    memcpy(buffer, value, length * sizeof(*buffer));
    buffer[length] = 0;
    return TRUE;
}

static HRESULT d2d_svg_element_create(struct d2d_svg_document *document, const WCHAR *tag_name,
        struct d2d_svg_element **element);

static BOOL d2d_svg_element_is_text_content(const struct d2d_svg_element *element)
{
    return !*element->tag_name;
}

static void d2d_svg_element_detach(struct d2d_svg_element *child)
{
    list_remove(&child->parent_entry);
    child->parent = NULL;
    ID2D1SvgElement_Release(&child->ID2D1SvgElement_iface);
}

/* Inserts new_child before reference (or last when reference is NULL), taking it from its old parent. */
static HRESULT d2d_svg_element_insert_child(struct d2d_svg_element *element, struct d2d_svg_element *new_child,
        struct d2d_svg_element *reference)
{
    struct d2d_svg_element *ancestor;

    if (!new_child || new_child->document != element->document || d2d_svg_element_is_text_content(element)
            || (reference && reference->parent != element) || new_child == reference)
        return E_INVALIDARG;
    for (ancestor = element; ancestor; ancestor = ancestor->parent)
    {
        if (ancestor == new_child)
            return E_INVALIDARG;
    }
    if (new_child->document && new_child->document->root == new_child)
        return E_INVALIDARG;

    ID2D1SvgElement_AddRef(&new_child->ID2D1SvgElement_iface);
    if (new_child->parent)
        d2d_svg_element_detach(new_child);
    list_add_before(reference ? &reference->parent_entry : &element->children, &new_child->parent_entry);
    new_child->parent = element;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_svg_element_QueryInterface(ID2D1SvgElement *iface, REFIID iid, void **out)
{
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_ID2D1SvgElement)
            || IsEqualGUID(iid, &IID_ID2D1Resource)
            || IsEqualGUID(iid, &IID_IUnknown))
    {
        ID2D1SvgElement_AddRef(iface);
        *out = iface;
        return S_OK;
    }

    WARN("%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(iid));

    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d2d_svg_element_AddRef(ID2D1SvgElement *iface)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);
    ULONG refcount = InterlockedIncrement(&element->refcount);

    TRACE("%p increasing refcount to %lu.\n", iface, refcount);

    return refcount;
}

static ULONG STDMETHODCALLTYPE d2d_svg_element_Release(ID2D1SvgElement *iface)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);
    ULONG refcount = InterlockedDecrement(&element->refcount);
    struct d2d_svg_element *child, *next;
    size_t i;

    TRACE("%p decreasing refcount to %lu.\n", iface, refcount);

    if (!refcount)
    {
        LIST_FOR_EACH_ENTRY_SAFE(child, next, &element->children, struct d2d_svg_element, parent_entry)
            d2d_svg_element_detach(child);
        if (element->document)
            list_remove(&element->document_entry);
        for (i = 0; i < element->attribute_count; ++i)
        {
            free(element->attributes[i].name);
            free(element->attributes[i].value);
        }
        free(element->attributes);
        free(element->tag_name);
        free(element->text);
        ID2D1Factory_Release(element->factory);
        free(element);
    }

    return refcount;
}

static void STDMETHODCALLTYPE d2d_svg_element_GetFactory(ID2D1SvgElement *iface, ID2D1Factory **factory)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);

    TRACE("iface %p, factory %p.\n", iface, factory);

    ID2D1Factory_AddRef(*factory = element->factory);
}

static void STDMETHODCALLTYPE d2d_svg_element_GetDocument(ID2D1SvgElement *iface, ID2D1SvgDocument **document)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);

    TRACE("iface %p, document %p.\n", iface, document);

    *document = NULL;
    if (element->document)
        ID2D1SvgDocument_AddRef(*document = &element->document->ID2D1SvgDocument_iface);
}

static HRESULT STDMETHODCALLTYPE d2d_svg_element_GetTagName(ID2D1SvgElement *iface, WCHAR *name, UINT32 name_count)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);

    TRACE("iface %p, name %p, name_count %u.\n", iface, name, name_count);

    return d2d_svg_copy_string(element->tag_name, name, name_count);
}

static UINT32 STDMETHODCALLTYPE d2d_svg_element_GetTagNameLength(ID2D1SvgElement *iface)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);

    TRACE("iface %p.\n", iface);

    return wcslen(element->tag_name);
}

static BOOL STDMETHODCALLTYPE d2d_svg_element_IsTextContent(ID2D1SvgElement *iface)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);

    TRACE("iface %p.\n", iface);

    return d2d_svg_element_is_text_content(element);
}

static void d2d_svg_element_return(struct d2d_svg_element *element, ID2D1SvgElement **out)
{
    *out = NULL;
    if (element)
        ID2D1SvgElement_AddRef(*out = &element->ID2D1SvgElement_iface);
}

static void STDMETHODCALLTYPE d2d_svg_element_GetParent(ID2D1SvgElement *iface, ID2D1SvgElement **parent)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);

    TRACE("iface %p, parent %p.\n", iface, parent);

    d2d_svg_element_return(element->parent, parent);
}

static BOOL STDMETHODCALLTYPE d2d_svg_element_HasChildren(ID2D1SvgElement *iface)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);

    TRACE("iface %p.\n", iface);

    return !list_empty(&element->children);
}

static struct d2d_svg_element *d2d_svg_element_from_entry(struct list *entry)
{
    return entry ? LIST_ENTRY(entry, struct d2d_svg_element, parent_entry) : NULL;
}

static void STDMETHODCALLTYPE d2d_svg_element_GetFirstChild(ID2D1SvgElement *iface, ID2D1SvgElement **child)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);

    TRACE("iface %p, child %p.\n", iface, child);

    d2d_svg_element_return(d2d_svg_element_from_entry(list_head(&element->children)), child);
}

static void STDMETHODCALLTYPE d2d_svg_element_GetLastChild(ID2D1SvgElement *iface, ID2D1SvgElement **child)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);

    TRACE("iface %p, child %p.\n", iface, child);

    d2d_svg_element_return(d2d_svg_element_from_entry(list_tail(&element->children)), child);
}

static HRESULT STDMETHODCALLTYPE d2d_svg_element_GetPreviousChild(ID2D1SvgElement *iface,
        ID2D1SvgElement *reference_child, ID2D1SvgElement **previous_child)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);
    struct d2d_svg_element *reference = unsafe_impl_from_ID2D1SvgElement(reference_child);

    TRACE("iface %p, reference_child %p, previous_child %p.\n", iface, reference_child, previous_child);

    *previous_child = NULL;
    if (!reference || reference->parent != element)
        return E_INVALIDARG;
    d2d_svg_element_return(d2d_svg_element_from_entry(list_prev(&element->children, &reference->parent_entry)),
            previous_child);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_svg_element_GetNextChild(ID2D1SvgElement *iface,
        ID2D1SvgElement *reference_child, ID2D1SvgElement **next_child)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);
    struct d2d_svg_element *reference = unsafe_impl_from_ID2D1SvgElement(reference_child);

    TRACE("iface %p, reference_child %p, next_child %p.\n", iface, reference_child, next_child);

    *next_child = NULL;
    if (!reference || reference->parent != element)
        return E_INVALIDARG;
    d2d_svg_element_return(d2d_svg_element_from_entry(list_next(&element->children, &reference->parent_entry)),
            next_child);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_svg_element_InsertChildBefore(ID2D1SvgElement *iface,
        ID2D1SvgElement *new_child, ID2D1SvgElement *reference_child)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);

    TRACE("iface %p, new_child %p, reference_child %p.\n", iface, new_child, reference_child);

    if (reference_child && !unsafe_impl_from_ID2D1SvgElement(reference_child))
        return E_INVALIDARG;
    return d2d_svg_element_insert_child(element, unsafe_impl_from_ID2D1SvgElement(new_child),
            unsafe_impl_from_ID2D1SvgElement(reference_child));
}

static HRESULT STDMETHODCALLTYPE d2d_svg_element_AppendChild(ID2D1SvgElement *iface, ID2D1SvgElement *new_child)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);

    TRACE("iface %p, new_child %p.\n", iface, new_child);

    return d2d_svg_element_insert_child(element, unsafe_impl_from_ID2D1SvgElement(new_child), NULL);
}

static HRESULT STDMETHODCALLTYPE d2d_svg_element_ReplaceChild(ID2D1SvgElement *iface,
        ID2D1SvgElement *new_child, ID2D1SvgElement *old_child)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);
    struct d2d_svg_element *old = unsafe_impl_from_ID2D1SvgElement(old_child);
    HRESULT hr;

    TRACE("iface %p, new_child %p, old_child %p.\n", iface, new_child, old_child);

    if (!old || old->parent != element)
        return E_INVALIDARG;
    if (new_child == old_child)
        return S_OK;
    if (FAILED(hr = d2d_svg_element_insert_child(element, unsafe_impl_from_ID2D1SvgElement(new_child), old)))
        return hr;
    d2d_svg_element_detach(old);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_svg_element_RemoveChild(ID2D1SvgElement *iface, ID2D1SvgElement *old_child)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);
    struct d2d_svg_element *old = unsafe_impl_from_ID2D1SvgElement(old_child);

    TRACE("iface %p, old_child %p.\n", iface, old_child);

    if (!old || old->parent != element)
        return E_INVALIDARG;
    d2d_svg_element_detach(old);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_svg_element_CreateChild(ID2D1SvgElement *iface,
        const WCHAR *tag_name, ID2D1SvgElement **new_child)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);
    struct d2d_svg_element *child;
    HRESULT hr;

    TRACE("iface %p, tag_name %s, new_child %p.\n", iface, debugstr_w(tag_name), new_child);

    *new_child = NULL;
    if (!tag_name || !element->document || d2d_svg_element_is_text_content(element))
        return E_INVALIDARG;
    if (FAILED(hr = d2d_svg_element_create(element->document, tag_name, &child)))
        return hr;
    if (FAILED(hr = d2d_svg_element_insert_child(element, child, NULL)))
    {
        ID2D1SvgElement_Release(&child->ID2D1SvgElement_iface);
        return hr;
    }
    *new_child = &child->ID2D1SvgElement_iface;
    return S_OK;
}

static BOOL STDMETHODCALLTYPE d2d_svg_element_IsAttributeSpecified(ID2D1SvgElement *iface,
        const WCHAR *name, BOOL *inherited)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);

    TRACE("iface %p, name %s, inherited %p.\n", iface, debugstr_w(name), inherited);

    if (inherited)
        *inherited = FALSE;
    return name && d2d_svg_element_find_attribute(element, name);
}

static UINT32 STDMETHODCALLTYPE d2d_svg_element_GetSpecifiedAttributeCount(ID2D1SvgElement *iface)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);

    TRACE("iface %p.\n", iface);

    return element->attribute_count;
}

static HRESULT STDMETHODCALLTYPE d2d_svg_element_GetSpecifiedAttributeName(ID2D1SvgElement *iface,
        UINT32 index, WCHAR *name, UINT32 name_count, BOOL *inherited)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);

    TRACE("iface %p, index %u, name %p, name_count %u, inherited %p.\n", iface, index, name, name_count, inherited);

    if (inherited)
        *inherited = FALSE;
    if (index >= element->attribute_count)
        return E_INVALIDARG;
    return d2d_svg_copy_string(element->attributes[index].name, name, name_count);
}

static HRESULT STDMETHODCALLTYPE d2d_svg_element_GetSpecifiedAttributeNameLength(ID2D1SvgElement *iface,
        UINT32 index, UINT32 *name_length, BOOL *inherited)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);

    TRACE("iface %p, index %u, name_length %p, inherited %p.\n", iface, index, name_length, inherited);

    if (inherited)
        *inherited = FALSE;
    if (index >= element->attribute_count)
        return E_INVALIDARG;
    *name_length = wcslen(element->attributes[index].name);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_svg_element_RemoveAttribute(ID2D1SvgElement *iface, const WCHAR *name)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);
    struct d2d_svg_attribute_value *attribute;

    TRACE("iface %p, name %s.\n", iface, debugstr_w(name));

    if (!name || !(attribute = d2d_svg_element_find_attribute(element, name)))
        return E_INVALIDARG;
    free(attribute->name);
    free(attribute->value);
    *attribute = element->attributes[--element->attribute_count];
    return S_OK;
}

/* shortcut: text is stored on the element itself instead of in a separate text content child. */
static HRESULT STDMETHODCALLTYPE d2d_svg_element_SetTextValue(ID2D1SvgElement *iface,
        const WCHAR *text, UINT32 text_count)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);
    WCHAR *copy;

    TRACE("iface %p, text %s, text_count %u.\n", iface, debugstr_wn(text, text_count), text_count);

    if (!text && text_count)
        return E_INVALIDARG;
    if (!(copy = malloc((text_count + 1) * sizeof(*copy))))
        return E_OUTOFMEMORY;
    if (text_count)
        memcpy(copy, text, text_count * sizeof(*copy));
    copy[text_count] = 0;
    free(element->text);
    element->text = copy;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_svg_element_GetTextValue(ID2D1SvgElement *iface, WCHAR *text, UINT32 text_count)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);

    TRACE("iface %p, text %p, text_count %u.\n", iface, text, text_count);

    return d2d_svg_copy_string(element->text ? element->text : L"", text, text_count);
}

static UINT32 STDMETHODCALLTYPE d2d_svg_element_GetTextValueLength(ID2D1SvgElement *iface)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);

    TRACE("iface %p.\n", iface);

    return element->text ? wcslen(element->text) : 0;
}

static HRESULT STDMETHODCALLTYPE d2d_svg_element_SetAttributeValue(ID2D1SvgElement *iface,
        const WCHAR *name, ID2D1SvgAttribute *value)
{
    FIXME("iface %p, name %s, value %p stub!\n", iface, debugstr_w(name), value);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_svg_element_SetAttributeValuePod(ID2D1SvgElement *iface,
        const WCHAR *name, D2D1_SVG_ATTRIBUTE_POD_TYPE type, const void *value, UINT32 value_size)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);
    WCHAR string[128];

    TRACE("iface %p, name %s, type %#x, value %p, value_size %u.\n", iface, debugstr_w(name), type, value, value_size);

    if (!value || !value_size || value_size != d2d_svg_pod_size(type)
            || !d2d_svg_format_pod(type, value, string, ARRAY_SIZE(string)))
        return E_INVALIDARG;
    return d2d_svg_element_set_attribute(element, name, string);
}

static HRESULT STDMETHODCALLTYPE d2d_svg_element_SetAttributeValueString(ID2D1SvgElement *iface,
        const WCHAR *name, D2D1_SVG_ATTRIBUTE_STRING_TYPE type, const WCHAR *value)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);

    TRACE("iface %p, name %s, type %#x, value %s.\n", iface, debugstr_w(name), type, debugstr_w(value));

    if (type != D2D1_SVG_ATTRIBUTE_STRING_TYPE_SVG && type != D2D1_SVG_ATTRIBUTE_STRING_TYPE_ID)
        return E_INVALIDARG;
    return d2d_svg_element_set_attribute(element, name, value);
}

static HRESULT STDMETHODCALLTYPE d2d_svg_element_GetAttributeValue(ID2D1SvgElement *iface,
        const WCHAR *name, REFIID iid, void **value)
{
    FIXME("iface %p, name %s, iid %s, value %p stub!\n", iface, debugstr_w(name), debugstr_guid(iid), value);

    *value = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_svg_element_GetAttributeValuePod(ID2D1SvgElement *iface,
        const WCHAR *name, D2D1_SVG_ATTRIBUTE_POD_TYPE type, void *value, UINT32 value_size)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);
    const WCHAR *string;

    TRACE("iface %p, name %s, type %#x, value %p, value_size %u.\n", iface, debugstr_w(name), type, value, value_size);

    if (!name || !value || !value_size || value_size != d2d_svg_pod_size(type))
        return E_INVALIDARG;
    if (!(string = d2d_svg_element_get_attribute(element, name)))
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    return d2d_svg_parse_pod(type, string, value) ? S_OK : E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE d2d_svg_element_GetAttributeValueString(ID2D1SvgElement *iface,
        const WCHAR *name, D2D1_SVG_ATTRIBUTE_STRING_TYPE type, WCHAR *value, UINT32 value_count)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);
    const WCHAR *string;

    TRACE("iface %p, name %s, type %#x, value %p, value_count %u.\n", iface, debugstr_w(name), type, value, value_count);

    if (!name)
        return E_INVALIDARG;
    if (!(string = d2d_svg_element_get_attribute(element, name)))
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    return d2d_svg_copy_string(string, value, value_count);
}

static HRESULT STDMETHODCALLTYPE d2d_svg_element_GetAttributeValueLength(ID2D1SvgElement *iface,
        const WCHAR *name, D2D1_SVG_ATTRIBUTE_STRING_TYPE type, UINT32 *value_length)
{
    struct d2d_svg_element *element = impl_from_ID2D1SvgElement(iface);
    const WCHAR *string;

    TRACE("iface %p, name %s, type %#x, value_length %p.\n", iface, debugstr_w(name), type, value_length);

    if (!name)
        return E_INVALIDARG;
    if (!(string = d2d_svg_element_get_attribute(element, name)))
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    *value_length = wcslen(string);
    return S_OK;
}

static const ID2D1SvgElementVtbl d2d_svg_element_vtbl =
{
    d2d_svg_element_QueryInterface,
    d2d_svg_element_AddRef,
    d2d_svg_element_Release,
    d2d_svg_element_GetFactory,
    d2d_svg_element_GetDocument,
    d2d_svg_element_GetTagName,
    d2d_svg_element_GetTagNameLength,
    d2d_svg_element_IsTextContent,
    d2d_svg_element_GetParent,
    d2d_svg_element_HasChildren,
    d2d_svg_element_GetFirstChild,
    d2d_svg_element_GetLastChild,
    d2d_svg_element_GetPreviousChild,
    d2d_svg_element_GetNextChild,
    d2d_svg_element_InsertChildBefore,
    d2d_svg_element_AppendChild,
    d2d_svg_element_ReplaceChild,
    d2d_svg_element_RemoveChild,
    d2d_svg_element_CreateChild,
    d2d_svg_element_IsAttributeSpecified,
    d2d_svg_element_GetSpecifiedAttributeCount,
    d2d_svg_element_GetSpecifiedAttributeName,
    d2d_svg_element_GetSpecifiedAttributeNameLength,
    d2d_svg_element_RemoveAttribute,
    d2d_svg_element_SetTextValue,
    d2d_svg_element_GetTextValue,
    d2d_svg_element_GetTextValueLength,
    d2d_svg_element_SetAttributeValue,
    d2d_svg_element_SetAttributeValuePod,
    d2d_svg_element_SetAttributeValueString,
    d2d_svg_element_GetAttributeValue,
    d2d_svg_element_GetAttributeValuePod,
    d2d_svg_element_GetAttributeValueString,
    d2d_svg_element_GetAttributeValueLength,
};

static HRESULT d2d_svg_element_create(struct d2d_svg_document *document, const WCHAR *tag_name,
        struct d2d_svg_element **element)
{
    struct d2d_svg_element *object;

    if (!(object = calloc(1, sizeof(*object))) || !(object->tag_name = wcsdup(tag_name)))
    {
        free(object);
        return E_OUTOFMEMORY;
    }
    object->ID2D1SvgElement_iface.lpVtbl = &d2d_svg_element_vtbl;
    object->refcount = 1;
    ID2D1Factory_AddRef(object->factory = document->factory);
    object->document = document;
    list_add_tail(&document->elements, &object->document_entry);
    list_init(&object->children);

    TRACE("Created element %p, tag %s.\n", object, debugstr_w(tag_name));
    *element = object;
    return S_OK;
}

/* Parsing. */

static HRESULT d2d_svg_document_parse(struct d2d_svg_document *document, IStream *stream,
        struct d2d_svg_element **subtree)
{
    struct d2d_svg_element *root = NULL, *current = NULL, *element;
    const WCHAR *name, *prefix, *value;
    IXmlReader *reader;
    XmlNodeType type;
    BOOL is_empty;
    HRESULT hr;

    *subtree = NULL;
    if (FAILED(hr = CreateXmlReader(&IID_IXmlReader, (void **)&reader, NULL)))
        return hr;
    if (FAILED(hr = IXmlReader_SetInput(reader, (IUnknown *)stream)))
        goto done;

    while ((hr = IXmlReader_Read(reader, &type)) == S_OK)
    {
        if (type == XmlNodeType_Element)
        {
            if (root && !current)
            {
                hr = WC_E_SYNTAX;
                break;
            }
            is_empty = IXmlReader_IsEmptyElement(reader);
            if (FAILED(hr = IXmlReader_GetLocalName(reader, &name, NULL))
                    || FAILED(hr = d2d_svg_element_create(document, name, &element)))
                break;
            if (!root)
                root = element;
            else
            {
                /* The parent keeps the element alive. */
                hr = d2d_svg_element_insert_child(current, element, NULL);
                ID2D1SvgElement_Release(&element->ID2D1SvgElement_iface);
                if (FAILED(hr))
                    break;
            }

            for (hr = IXmlReader_MoveToFirstAttribute(reader); hr == S_OK; hr = IXmlReader_MoveToNextAttribute(reader))
            {
                if (FAILED(hr = IXmlReader_GetPrefix(reader, &prefix, NULL))
                        || FAILED(hr = IXmlReader_GetLocalName(reader, &name, NULL))
                        || FAILED(hr = IXmlReader_GetValue(reader, &value, NULL)))
                    break;
                if (!wcscmp(prefix, L"xmlns") || !wcscmp(name, L"xmlns"))
                    continue;
                if (FAILED(hr = d2d_svg_element_set_attribute(element, name, value)))
                    break;
            }
            if (FAILED(hr))
                break;
            IXmlReader_MoveToElement(reader);
            if (!is_empty)
                current = element;
        }
        else if (type == XmlNodeType_EndElement)
        {
            current = current ? current->parent : NULL;
        }
        else if ((type == XmlNodeType_Text || type == XmlNodeType_CDATA) && current)
        {
            if (FAILED(hr = IXmlReader_GetValue(reader, &value, NULL))
                    || FAILED(hr = ID2D1SvgElement_SetTextValue(&current->ID2D1SvgElement_iface, value, wcslen(value))))
                break;
        }
    }

    if (hr == S_FALSE)
        hr = root ? S_OK : WC_E_SYNTAX;
done:
    IXmlReader_Release(reader);
    if (FAILED(hr))
    {
        WARN("Failed to parse the SVG document, hr %#lx.\n", hr);
        if (root)
            ID2D1SvgElement_Release(&root->ID2D1SvgElement_iface);
        return hr;
    }
    *subtree = root;
    return S_OK;
}

static struct d2d_svg_element *d2d_svg_element_find_by_id(struct d2d_svg_element *element, const WCHAR *id)
{
    struct d2d_svg_element *child, *found;
    const WCHAR *element_id;

    if ((element_id = d2d_svg_element_get_attribute(element, L"id")) && !wcscmp(element_id, id))
        return element;
    LIST_FOR_EACH_ENTRY(child, &element->children, struct d2d_svg_element, parent_entry)
    {
        if ((found = d2d_svg_element_find_by_id(child, id)))
            return found;
    }
    return NULL;
}

/* Documents. */

static HRESULT STDMETHODCALLTYPE d2d_svg_document_QueryInterface(ID2D1SvgDocument *iface, REFIID iid, void **out)
{
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_ID2D1SvgDocument)
            || IsEqualGUID(iid, &IID_ID2D1Resource)
            || IsEqualGUID(iid, &IID_IUnknown))
    {
        ID2D1SvgDocument_AddRef(iface);
        *out = iface;
        return S_OK;
    }

    WARN("%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(iid));

    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d2d_svg_document_AddRef(ID2D1SvgDocument *iface)
{
    struct d2d_svg_document *document = impl_from_ID2D1SvgDocument(iface);
    ULONG refcount = InterlockedIncrement(&document->refcount);

    TRACE("%p increasing refcount to %lu.\n", iface, refcount);

    return refcount;
}

static ULONG STDMETHODCALLTYPE d2d_svg_document_Release(ID2D1SvgDocument *iface)
{
    struct d2d_svg_document *document = impl_from_ID2D1SvgDocument(iface);
    ULONG refcount = InterlockedDecrement(&document->refcount);
    struct d2d_svg_element *element, *next;

    TRACE("%p decreasing refcount to %lu.\n", iface, refcount);

    if (!refcount)
    {
        if (document->root)
            ID2D1SvgElement_Release(&document->root->ID2D1SvgElement_iface);
        /* Elements the application still holds outlive the document. */
        LIST_FOR_EACH_ENTRY_SAFE(element, next, &document->elements, struct d2d_svg_element, document_entry)
        {
            list_remove(&element->document_entry);
            element->document = NULL;
        }
        ID2D1Factory_Release(document->factory);
        free(document);
    }

    return refcount;
}

static void STDMETHODCALLTYPE d2d_svg_document_GetFactory(ID2D1SvgDocument *iface, ID2D1Factory **factory)
{
    struct d2d_svg_document *document = impl_from_ID2D1SvgDocument(iface);

    TRACE("iface %p, factory %p.\n", iface, factory);

    ID2D1Factory_AddRef(*factory = document->factory);
}

static HRESULT STDMETHODCALLTYPE d2d_svg_document_SetViewportSize(ID2D1SvgDocument *iface, D2D1_SIZE_F viewport_size)
{
    struct d2d_svg_document *document = impl_from_ID2D1SvgDocument(iface);

    TRACE("iface %p, viewport_size {%.8e, %.8e}.\n", iface, viewport_size.width, viewport_size.height);

    document->viewport_size = viewport_size;
    return S_OK;
}

static D2D1_SIZE_F * STDMETHODCALLTYPE d2d_svg_document_GetViewportSize(ID2D1SvgDocument *iface,
        D2D1_SIZE_F *viewport_size)
{
    struct d2d_svg_document *document = impl_from_ID2D1SvgDocument(iface);

    TRACE("iface %p, viewport_size %p.\n", iface, viewport_size);

    *viewport_size = document->viewport_size;
    return viewport_size;
}

static HRESULT STDMETHODCALLTYPE d2d_svg_document_SetRoot(ID2D1SvgDocument *iface, ID2D1SvgElement *root)
{
    struct d2d_svg_document *document = impl_from_ID2D1SvgDocument(iface);
    struct d2d_svg_element *element = unsafe_impl_from_ID2D1SvgElement(root);

    TRACE("iface %p, root %p.\n", iface, root);

    if (root && (!element || element->document != document || wcscmp(element->tag_name, L"svg")))
        return E_INVALIDARG;
    if (element == document->root)
        return S_OK;
    if (element)
    {
        ID2D1SvgElement_AddRef(root);
        if (element->parent)
            d2d_svg_element_detach(element);
    }
    if (document->root)
        ID2D1SvgElement_Release(&document->root->ID2D1SvgElement_iface);
    document->root = element;
    return S_OK;
}

static void STDMETHODCALLTYPE d2d_svg_document_GetRoot(ID2D1SvgDocument *iface, ID2D1SvgElement **root)
{
    struct d2d_svg_document *document = impl_from_ID2D1SvgDocument(iface);

    TRACE("iface %p, root %p.\n", iface, root);

    d2d_svg_element_return(document->root, root);
}

static HRESULT STDMETHODCALLTYPE d2d_svg_document_FindElementById(ID2D1SvgDocument *iface,
        const WCHAR *id, ID2D1SvgElement **element)
{
    struct d2d_svg_document *document = impl_from_ID2D1SvgDocument(iface);

    TRACE("iface %p, id %s, element %p.\n", iface, debugstr_w(id), element);

    *element = NULL;
    if (!id)
        return E_INVALIDARG;
    if (document->root)
        d2d_svg_element_return(d2d_svg_element_find_by_id(document->root, id), element);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_svg_document_Serialize(ID2D1SvgDocument *iface,
        IStream *output_xml_stream, ID2D1SvgElement *subtree)
{
    FIXME("iface %p, output_xml_stream %p, subtree %p stub!\n", iface, output_xml_stream, subtree);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_svg_document_Deserialize(ID2D1SvgDocument *iface,
        IStream *input_xml_stream, ID2D1SvgElement **subtree)
{
    struct d2d_svg_document *document = impl_from_ID2D1SvgDocument(iface);
    struct d2d_svg_element *element;
    HRESULT hr;

    TRACE("iface %p, input_xml_stream %p, subtree %p.\n", iface, input_xml_stream, subtree);

    *subtree = NULL;
    if (!input_xml_stream)
        return E_INVALIDARG;
    if (SUCCEEDED(hr = d2d_svg_document_parse(document, input_xml_stream, &element)))
        *subtree = &element->ID2D1SvgElement_iface;
    return hr;
}

static HRESULT STDMETHODCALLTYPE d2d_svg_document_CreatePaint(ID2D1SvgDocument *iface,
        D2D1_SVG_PAINT_TYPE paint_type, const D2D1_COLOR_F *color, const WCHAR *id, ID2D1SvgPaint **paint)
{
    FIXME("iface %p, paint_type %#x, color %p, id %s, paint %p stub!\n", iface, paint_type, color,
            debugstr_w(id), paint);

    *paint = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_svg_document_CreateStrokeDashArray(ID2D1SvgDocument *iface,
        const D2D1_SVG_LENGTH *dashes, UINT32 dashes_count, ID2D1SvgStrokeDashArray **stroke_dash_array)
{
    FIXME("iface %p, dashes %p, dashes_count %u, stroke_dash_array %p stub!\n", iface, dashes, dashes_count,
            stroke_dash_array);

    *stroke_dash_array = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_svg_document_CreatePointCollection(ID2D1SvgDocument *iface,
        const D2D1_POINT_2F *points, UINT32 points_count, ID2D1SvgPointCollection **point_collection)
{
    FIXME("iface %p, points %p, points_count %u, point_collection %p stub!\n", iface, points, points_count,
            point_collection);

    *point_collection = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_svg_document_CreatePathData(ID2D1SvgDocument *iface,
        const float *segment_data, UINT32 segment_data_count, const D2D1_SVG_PATH_COMMAND *commands,
        UINT32 commands_count, ID2D1SvgPathData **path_data)
{
    FIXME("iface %p, segment_data %p, segment_data_count %u, commands %p, commands_count %u, path_data %p stub!\n",
            iface, segment_data, segment_data_count, commands, commands_count, path_data);

    *path_data = NULL;
    return E_NOTIMPL;
}

static const ID2D1SvgDocumentVtbl d2d_svg_document_vtbl =
{
    d2d_svg_document_QueryInterface,
    d2d_svg_document_AddRef,
    d2d_svg_document_Release,
    d2d_svg_document_GetFactory,
    d2d_svg_document_SetViewportSize,
    d2d_svg_document_GetViewportSize,
    d2d_svg_document_SetRoot,
    d2d_svg_document_GetRoot,
    d2d_svg_document_FindElementById,
    d2d_svg_document_Serialize,
    d2d_svg_document_Deserialize,
    d2d_svg_document_CreatePaint,
    d2d_svg_document_CreateStrokeDashArray,
    d2d_svg_document_CreatePointCollection,
    d2d_svg_document_CreatePathData,
};

HRESULT d2d_svg_document_create(ID2D1Factory *factory, IStream *stream, D2D1_SIZE_F viewport_size,
        ID2D1SvgDocument **out)
{
    struct d2d_svg_document *document;
    struct d2d_svg_element *root;
    HRESULT hr;

    *out = NULL;
    if (!(document = calloc(1, sizeof(*document))))
        return E_OUTOFMEMORY;
    document->ID2D1SvgDocument_iface.lpVtbl = &d2d_svg_document_vtbl;
    document->refcount = 1;
    ID2D1Factory_AddRef(document->factory = factory);
    document->viewport_size = viewport_size;
    list_init(&document->elements);

    /* Without a stream the document starts with an empty svg root. */
    hr = stream ? d2d_svg_document_parse(document, stream, &root) : d2d_svg_element_create(document, L"svg", &root);
    if (SUCCEEDED(hr))
    {
        hr = d2d_svg_document_SetRoot(&document->ID2D1SvgDocument_iface, &root->ID2D1SvgElement_iface);
        ID2D1SvgElement_Release(&root->ID2D1SvgElement_iface);
    }
    if (FAILED(hr))
    {
        ID2D1SvgDocument_Release(&document->ID2D1SvgDocument_iface);
        return hr;
    }

    TRACE("Created document %p.\n", document);
    *out = &document->ID2D1SvgDocument_iface;
    return S_OK;
}

/* Drawing. */

struct d2d_svg_paint
{
    BOOL enabled;
    BOOL current_color;
    D2D1_COLOR_F color;
};

struct d2d_svg_draw_state
{
    D2D1_MATRIX_3X2_F transform;
    D2D1_SIZE_F viewport;
    struct d2d_svg_paint fill, stroke;
    D2D1_COLOR_F color;
    float opacity, fill_opacity, stroke_opacity, stroke_width, miter_limit;
    UINT32 fill_rule, line_cap, line_join;
    BOOL visible;
    unsigned int depth;
};

struct d2d_svg_drawer
{
    ID2D1DeviceContext6 *context;
    ID2D1Factory *factory;
    struct d2d_svg_document *document;
};

static void d2d_svg_parse_paint(const struct d2d_svg_document *document, const WCHAR *value,
        struct d2d_svg_paint *paint)
{
    struct d2d_svg_element *target, *stop;
    WCHAR id[128], stop_value[64];
    const WCHAR *end;
    float opacity;

    while (iswspace(*value))
        ++value;
    if (!wcscmp(value, L"none"))
        paint->enabled = FALSE;
    else if (!wcscmp(value, L"currentColor"))
        paint->enabled = paint->current_color = TRUE;
    else if (!wcsncmp(value, L"url(#", 5) && (end = wcschr(value, ')')))
    {
        /* shortcut: a gradient paints in the colour of its first stop; implement real gradients if icons need them. */
        swprintf(id, ARRAY_SIZE(id), L"%.*s", (int)(end - value - 5), value + 5);
        target = document->root ? d2d_svg_element_find_by_id(document->root, id) : NULL;
        stop = target ? d2d_svg_element_from_entry(list_head(&target->children)) : NULL;
        if (stop && d2d_svg_element_get_property(stop, L"stop-color", stop_value, ARRAY_SIZE(stop_value))
                && d2d_svg_parse_color(stop_value, &paint->color))
        {
            if (d2d_svg_element_get_property(stop, L"stop-opacity", stop_value, ARRAY_SIZE(stop_value))
                    && d2d_svg_parse_length(stop_value, 1.0f, &opacity))
                paint->color.a *= opacity;
            paint->enabled = TRUE;
            paint->current_color = FALSE;
            return;
        }
        FIXME("Unsupported paint server %s.\n", debugstr_w(value));
        paint->enabled = FALSE;
        /* An optional fallback paint follows the reference. */
        if (!d2d_svg_is_empty(end + 1))
            d2d_svg_parse_paint(document, end + 1, paint);
    }
    else if (d2d_svg_parse_color(value, &paint->color))
    {
        paint->enabled = TRUE;
        paint->current_color = FALSE;
    }
}

/* Applies the element's presentation properties; inherited ones stay when not specified or invalid. */
static void d2d_svg_apply_properties(const struct d2d_svg_drawer *drawer, const struct d2d_svg_element *element,
        struct d2d_svg_draw_state *state)
{
    float diagonal = sqrtf((state->viewport.width * state->viewport.width
            + state->viewport.height * state->viewport.height) / 2.0f), number;
    D2D1_MATRIX_3X2_F transform;
    WCHAR value[1024];
    UINT32 keyword;

    if (d2d_svg_element_get_property(element, L"color", value, ARRAY_SIZE(value)))
        d2d_svg_parse_color(value, &state->color);
    if (d2d_svg_element_get_property(element, L"fill", value, ARRAY_SIZE(value)))
        d2d_svg_parse_paint(drawer->document, value, &state->fill);
    if (d2d_svg_element_get_property(element, L"stroke", value, ARRAY_SIZE(value)))
        d2d_svg_parse_paint(drawer->document, value, &state->stroke);
    if (d2d_svg_element_get_property(element, L"fill-opacity", value, ARRAY_SIZE(value))
            && d2d_svg_parse_length(value, 1.0f, &number))
        state->fill_opacity = min(max(number, 0.0f), 1.0f);
    if (d2d_svg_element_get_property(element, L"stroke-opacity", value, ARRAY_SIZE(value))
            && d2d_svg_parse_length(value, 1.0f, &number))
        state->stroke_opacity = min(max(number, 0.0f), 1.0f);
    /* shortcut: group opacity multiplies into the descendants' paints, so overlapping children blend differently. */
    if (d2d_svg_element_get_property(element, L"opacity", value, ARRAY_SIZE(value))
            && d2d_svg_parse_length(value, 1.0f, &number))
        state->opacity *= min(max(number, 0.0f), 1.0f);
    if (d2d_svg_element_get_property(element, L"stroke-width", value, ARRAY_SIZE(value))
            && d2d_svg_parse_length(value, diagonal, &number) && number >= 0.0f)
        state->stroke_width = number;
    if (d2d_svg_element_get_property(element, L"stroke-miterlimit", value, ARRAY_SIZE(value))
            && d2d_svg_parse_length(value, 0.0f, &number) && number >= 1.0f)
        state->miter_limit = number;
    if (d2d_svg_element_get_property(element, L"fill-rule", value, ARRAY_SIZE(value)))
        d2d_svg_parse_keyword(D2D1_SVG_ATTRIBUTE_POD_TYPE_FILL_MODE, value, &state->fill_rule);
    if (d2d_svg_element_get_property(element, L"stroke-linecap", value, ARRAY_SIZE(value)))
        d2d_svg_parse_keyword(D2D1_SVG_ATTRIBUTE_POD_TYPE_LINE_CAP, value, &state->line_cap);
    if (d2d_svg_element_get_property(element, L"stroke-linejoin", value, ARRAY_SIZE(value)))
        d2d_svg_parse_keyword(D2D1_SVG_ATTRIBUTE_POD_TYPE_LINE_JOIN, value, &state->line_join);
    if (d2d_svg_element_get_property(element, L"visibility", value, ARRAY_SIZE(value))
            && d2d_svg_parse_keyword(D2D1_SVG_ATTRIBUTE_POD_TYPE_VISIBILITY, value, &keyword))
        state->visible = keyword == D2D1_SVG_VISIBILITY_VISIBLE;
    if (d2d_svg_element_get_property(element, L"transform", value, ARRAY_SIZE(value))
            && d2d_svg_parse_transform(value, &transform))
    {
        d2d_matrix_multiply(&transform, &state->transform);
        state->transform = transform;
    }
}

static float d2d_svg_element_get_length(const struct d2d_svg_element *element, const WCHAR *name,
        float reference, float default_value)
{
    const WCHAR *value = d2d_svg_element_get_attribute(element, name);
    float length;

    return value && d2d_svg_parse_length(value, reference, &length) ? length : default_value;
}

static void d2d_svg_add_translation(struct d2d_svg_draw_state *state, float x, float y)
{
    D2D1_MATRIX_3X2_F translation = {{{1.0f, 0.0f, 0.0f, 1.0f, x, y}}};

    d2d_matrix_multiply(&translation, &state->transform);
    state->transform = translation;
}

/* Adds SVG path data to the sink; it stops at the first error, as the SVG specification says. */
static void d2d_svg_add_path_data(ID2D1GeometrySink *sink, const WCHAR *data)
{
    static const WCHAR commands[] = L"MmLlHhVvCcSsQqTtAaZz";
    static const unsigned int argument_counts[] = {2, 2, 1, 1, 6, 4, 4, 2, 7, 0};
    D2D1_POINT_2F current = {0.0f, 0.0f}, start = {0.0f, 0.0f}, control = {0.0f, 0.0f}, base, end;
    WCHAR command = 0, previous = 0, upper;
    D2D1_QUADRATIC_BEZIER_SEGMENT quadratic;
    BOOL in_figure = FALSE, relative;
    D2D1_BEZIER_SEGMENT cubic;
    D2D1_ARC_SEGMENT arc;
    unsigned int i, count;
    float values[7];

    for (;;)
    {
        d2d_svg_skip_separators(&data);
        if (!*data)
            break;
        if (wcschr(commands, *data))
            command = *data++;
        else if (!command || command == 'Z' || command == 'z')
            break;
        count = argument_counts[(wcschr(commands, command) - commands) / 2];
        upper = towupper(command);
        relative = command != upper;

        for (i = 0; i < count; ++i)
        {
            if (!(upper == 'A' && (i == 3 || i == 4) ? d2d_svg_parse_flag(&data, &values[i])
                    : d2d_svg_parse_number(&data, &values[i])))
                break;
        }
        if (i < count)
            break;

        if (upper == 'Z')
        {
            if (in_figure)
                ID2D1GeometrySink_EndFigure(sink, D2D1_FIGURE_END_CLOSED);
            in_figure = FALSE;
            current = start;
            previous = upper;
            continue;
        }

        base = relative ? current : (D2D1_POINT_2F){0.0f, 0.0f};
        /* All commands but H and V end with a coordinate pair; those two set the end point below. */
        if (count >= 2)
        {
            end.x = base.x + values[count - 2];
            end.y = base.y + values[count - 1];
        }
        if (upper == 'M')
        {
            if (in_figure)
                ID2D1GeometrySink_EndFigure(sink, D2D1_FIGURE_END_OPEN);
            ID2D1GeometrySink_BeginFigure(sink, end, D2D1_FIGURE_BEGIN_FILLED);
            in_figure = TRUE;
            current = start = end;
            previous = upper;
            /* Further coordinate pairs are implicit line commands. */
            command = relative ? 'l' : 'L';
            continue;
        }
        if (!in_figure)
        {
            ID2D1GeometrySink_BeginFigure(sink, current, D2D1_FIGURE_BEGIN_FILLED);
            in_figure = TRUE;
            start = current;
        }

        switch (upper)
        {
            case 'H':
                end.x = (relative ? current.x : 0.0f) + values[0];
                end.y = current.y;
                ID2D1GeometrySink_AddLine(sink, end);
                break;
            case 'V':
                end.x = current.x;
                end.y = (relative ? current.y : 0.0f) + values[0];
                ID2D1GeometrySink_AddLine(sink, end);
                break;
            case 'L':
                ID2D1GeometrySink_AddLine(sink, end);
                break;
            case 'C':
            case 'S':
                if (upper == 'C')
                    d2d_point_set(&cubic.point1, base.x + values[0], base.y + values[1]);
                else if (previous == 'C' || previous == 'S')
                    d2d_point_set(&cubic.point1, 2.0f * current.x - control.x, 2.0f * current.y - control.y);
                else
                    cubic.point1 = current;
                d2d_point_set(&cubic.point2, base.x + values[count - 4], base.y + values[count - 3]);
                cubic.point3 = end;
                ID2D1GeometrySink_AddBezier(sink, &cubic);
                control = cubic.point2;
                break;
            case 'Q':
            case 'T':
                if (upper == 'Q')
                    d2d_point_set(&quadratic.point1, base.x + values[0], base.y + values[1]);
                else if (previous == 'Q' || previous == 'T')
                    d2d_point_set(&quadratic.point1, 2.0f * current.x - control.x, 2.0f * current.y - control.y);
                else
                    quadratic.point1 = current;
                quadratic.point2 = end;
                ID2D1GeometrySink_AddQuadraticBezier(sink, &quadratic);
                control = quadratic.point1;
                break;
            case 'A':
                arc.point = end;
                arc.size.width = values[0];
                arc.size.height = values[1];
                arc.rotationAngle = values[2];
                arc.arcSize = values[3] != 0.0f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL;
                arc.sweepDirection = values[4] != 0.0f ? D2D1_SWEEP_DIRECTION_CLOCKWISE
                        : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE;
                ID2D1GeometrySink_AddArc(sink, &arc);
                break;
        }
        current = end;
        previous = upper;
    }
    if (in_figure)
        ID2D1GeometrySink_EndFigure(sink, D2D1_FIGURE_END_OPEN);
}

static void d2d_svg_add_points(ID2D1GeometrySink *sink, const WCHAR *points, BOOL closed)
{
    BOOL in_figure = FALSE;
    D2D1_POINT_2F point;

    while (points && d2d_svg_parse_number(&points, &point.x) && d2d_svg_parse_number(&points, &point.y))
    {
        if (in_figure)
            ID2D1GeometrySink_AddLine(sink, point);
        else
            ID2D1GeometrySink_BeginFigure(sink, point, D2D1_FIGURE_BEGIN_FILLED);
        in_figure = TRUE;
    }
    if (in_figure)
        ID2D1GeometrySink_EndFigure(sink, closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
}

static ID2D1Geometry *d2d_svg_create_shape_geometry(const struct d2d_svg_drawer *drawer,
        const struct d2d_svg_element *element, const struct d2d_svg_draw_state *state)
{
    float width = state->viewport.width, height = state->viewport.height;
    float diagonal = sqrtf((width * width + height * height) / 2.0f);
    const WCHAR *tag = element->tag_name, *path_data;
    ID2D1PathGeometry *path_geometry;
    D2D1_ROUNDED_RECT rounded_rect;
    ID2D1Geometry *geometry = NULL;
    ID2D1GeometrySink *sink;
    D2D1_ELLIPSE ellipse;
    D2D1_POINT_2F point;
    D2D1_RECT_F *rect = &rounded_rect.rect;

    if (!wcscmp(tag, L"rect"))
    {
        rect->left = d2d_svg_element_get_length(element, L"x", width, 0.0f);
        rect->top = d2d_svg_element_get_length(element, L"y", height, 0.0f);
        rect->right = rect->left + d2d_svg_element_get_length(element, L"width", width, 0.0f);
        rect->bottom = rect->top + d2d_svg_element_get_length(element, L"height", height, 0.0f);
        if (rect->right <= rect->left || rect->bottom <= rect->top)
            return NULL;
        /* A missing corner radius takes the other one. */
        rounded_rect.radiusX = d2d_svg_element_get_length(element, L"rx", width, -1.0f);
        rounded_rect.radiusY = d2d_svg_element_get_length(element, L"ry", height, -1.0f);
        if (rounded_rect.radiusX < 0.0f)
            rounded_rect.radiusX = max(rounded_rect.radiusY, 0.0f);
        if (rounded_rect.radiusY < 0.0f)
            rounded_rect.radiusY = rounded_rect.radiusX;
        rounded_rect.radiusX = min(rounded_rect.radiusX, (rect->right - rect->left) / 2.0f);
        rounded_rect.radiusY = min(rounded_rect.radiusY, (rect->bottom - rect->top) / 2.0f);
        if (rounded_rect.radiusX > 0.0f && rounded_rect.radiusY > 0.0f)
            ID2D1Factory_CreateRoundedRectangleGeometry(drawer->factory, &rounded_rect,
                    (ID2D1RoundedRectangleGeometry **)&geometry);
        else
            ID2D1Factory_CreateRectangleGeometry(drawer->factory, rect, (ID2D1RectangleGeometry **)&geometry);
        return geometry;
    }
    if (!wcscmp(tag, L"circle") || !wcscmp(tag, L"ellipse"))
    {
        ellipse.point.x = d2d_svg_element_get_length(element, L"cx", width, 0.0f);
        ellipse.point.y = d2d_svg_element_get_length(element, L"cy", height, 0.0f);
        if (!wcscmp(tag, L"circle"))
            ellipse.radiusX = ellipse.radiusY = d2d_svg_element_get_length(element, L"r", diagonal, 0.0f);
        else
        {
            ellipse.radiusX = d2d_svg_element_get_length(element, L"rx", width, 0.0f);
            ellipse.radiusY = d2d_svg_element_get_length(element, L"ry", height, 0.0f);
        }
        if (ellipse.radiusX <= 0.0f || ellipse.radiusY <= 0.0f)
            return NULL;
        ID2D1Factory_CreateEllipseGeometry(drawer->factory, &ellipse, (ID2D1EllipseGeometry **)&geometry);
        return geometry;
    }
    if (wcscmp(tag, L"path") && wcscmp(tag, L"line") && wcscmp(tag, L"polyline") && wcscmp(tag, L"polygon"))
        return NULL;

    if (FAILED(ID2D1Factory_CreatePathGeometry(drawer->factory, &path_geometry)))
        return NULL;
    if (FAILED(ID2D1PathGeometry_Open(path_geometry, &sink)))
    {
        ID2D1PathGeometry_Release(path_geometry);
        return NULL;
    }
    ID2D1GeometrySink_SetFillMode(sink, state->fill_rule);
    if (!wcscmp(tag, L"path"))
    {
        path_data = d2d_svg_element_get_attribute(element, L"d");
        d2d_svg_add_path_data(sink, path_data ? path_data : L"");
    }
    else if (!wcscmp(tag, L"line"))
    {
        point.x = d2d_svg_element_get_length(element, L"x1", width, 0.0f);
        point.y = d2d_svg_element_get_length(element, L"y1", height, 0.0f);
        ID2D1GeometrySink_BeginFigure(sink, point, D2D1_FIGURE_BEGIN_HOLLOW);
        point.x = d2d_svg_element_get_length(element, L"x2", width, 0.0f);
        point.y = d2d_svg_element_get_length(element, L"y2", height, 0.0f);
        ID2D1GeometrySink_AddLine(sink, point);
        ID2D1GeometrySink_EndFigure(sink, D2D1_FIGURE_END_OPEN);
    }
    else
        d2d_svg_add_points(sink, d2d_svg_element_get_attribute(element, L"points"), !wcscmp(tag, L"polygon"));

    if (FAILED(ID2D1GeometrySink_Close(sink)))
        WARN("Failed to close the path geometry of element %p.\n", element);
    ID2D1GeometrySink_Release(sink);
    return (ID2D1Geometry *)path_geometry;
}

static void d2d_svg_draw_geometry(const struct d2d_svg_drawer *drawer, ID2D1Geometry *geometry,
        const struct d2d_svg_draw_state *state)
{
    D2D1_STROKE_STYLE_PROPERTIES stroke_properties;
    ID2D1StrokeStyle *stroke_style = NULL;
    ID2D1SolidColorBrush *brush;
    D2D1_COLOR_F color;

    if (!state->visible)
        return;
    ID2D1DeviceContext6_SetTransform(drawer->context, &state->transform);

    if (state->fill.enabled)
    {
        color = state->fill.current_color ? state->color : state->fill.color;
        color.a *= state->fill_opacity * state->opacity;
        if (SUCCEEDED(ID2D1DeviceContext6_CreateSolidColorBrush(drawer->context, &color, NULL, &brush)))
        {
            ID2D1DeviceContext6_FillGeometry(drawer->context, geometry, (ID2D1Brush *)brush, NULL);
            ID2D1SolidColorBrush_Release(brush);
        }
    }

    if (state->stroke.enabled && state->stroke_width > 0.0f)
    {
        color = state->stroke.current_color ? state->color : state->stroke.color;
        color.a *= state->stroke_opacity * state->opacity;
        /* shortcut: stroke-dasharray is not applied; the stroke draws solid. */
        memset(&stroke_properties, 0, sizeof(stroke_properties));
        stroke_properties.startCap = stroke_properties.endCap = stroke_properties.dashCap = state->line_cap;
        stroke_properties.lineJoin = state->line_join;
        stroke_properties.miterLimit = state->miter_limit;
        ID2D1Factory_CreateStrokeStyle(drawer->factory, &stroke_properties, NULL, 0, &stroke_style);
        if (SUCCEEDED(ID2D1DeviceContext6_CreateSolidColorBrush(drawer->context, &color, NULL, &brush)))
        {
            ID2D1DeviceContext6_DrawGeometry(drawer->context, geometry, (ID2D1Brush *)brush,
                    state->stroke_width, stroke_style);
            ID2D1SolidColorBrush_Release(brush);
        }
        if (stroke_style)
            ID2D1StrokeStyle_Release(stroke_style);
    }
}

/* Maps the viewBox onto the viewport, following preserveAspectRatio. */
static void d2d_svg_apply_viewbox(const struct d2d_svg_element *element, struct d2d_svg_draw_state *state)
{
    D2D1_SVG_PRESERVE_ASPECT_RATIO aspect = {FALSE, D2D1_SVG_ASPECT_ALIGN_X_MID_Y_MID, D2D1_SVG_ASPECT_SCALING_MEET};
    const WCHAR *aspect_string = d2d_svg_element_get_attribute(element, L"preserveAspectRatio");
    const WCHAR *viewbox_string = d2d_svg_element_get_attribute(element, L"viewBox");
    D2D1_MATRIX_3X2_F transform = {{{1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f}}};
    float scale_x, scale_y;
    D2D1_SVG_VIEWBOX viewbox;

    if (!viewbox_string || !d2d_svg_parse_viewbox(viewbox_string, &viewbox)
            || viewbox.width <= 0.0f || viewbox.height <= 0.0f)
        return;
    if (aspect_string)
        d2d_svg_parse_preserve_aspect_ratio(aspect_string, &aspect);

    scale_x = state->viewport.width / viewbox.width;
    scale_y = state->viewport.height / viewbox.height;
    if (aspect.align != D2D1_SVG_ASPECT_ALIGN_NONE)
    {
        scale_x = scale_y = aspect.meetOrSlice == D2D1_SVG_ASPECT_SCALING_MEET
                ? min(scale_x, scale_y) : max(scale_x, scale_y);
        /* The alignments run xMin, xMid, xMax for each of yMin, yMid, yMax. */
        transform._31 = (state->viewport.width - viewbox.width * scale_x) * ((aspect.align - 1) % 3) / 2.0f;
        transform._32 = (state->viewport.height - viewbox.height * scale_y) * ((aspect.align - 1) / 3) / 2.0f;
    }
    transform._11 = scale_x;
    transform._22 = scale_y;
    transform._31 -= viewbox.x * scale_x;
    transform._32 -= viewbox.y * scale_y;

    d2d_matrix_multiply(&transform, &state->transform);
    state->transform = transform;
    state->viewport.width = viewbox.width;
    state->viewport.height = viewbox.height;
}

static void d2d_svg_draw_element(const struct d2d_svg_drawer *drawer, const struct d2d_svg_element *element,
        const struct d2d_svg_draw_state *parent_state);

static void d2d_svg_draw_children(const struct d2d_svg_drawer *drawer, const struct d2d_svg_element *element,
        const struct d2d_svg_draw_state *state)
{
    const struct d2d_svg_element *child;

    LIST_FOR_EACH_ENTRY(child, &element->children, struct d2d_svg_element, parent_entry)
        d2d_svg_draw_element(drawer, child, state);
}

static void d2d_svg_draw_element(const struct d2d_svg_drawer *drawer, const struct d2d_svg_element *element,
        const struct d2d_svg_draw_state *parent_state)
{
    struct d2d_svg_draw_state state = *parent_state;
    const WCHAR *tag = element->tag_name, *href;
    struct d2d_svg_element *target;
    ID2D1Geometry *geometry;
    D2D1_RECT_F clip;
    WCHAR value[16];

    /* The depth limit also stops "use" elements that reference their own ancestors. */
    if (d2d_svg_element_is_text_content(element) || ++state.depth > 64)
        return;
    if (d2d_svg_element_get_property(element, L"display", value, ARRAY_SIZE(value)) && !wcscmp(value, L"none"))
        return;
    d2d_svg_apply_properties(drawer, element, &state);

    if (!wcscmp(tag, L"svg"))
    {
        if (element != drawer->document->root)
            d2d_svg_add_translation(&state, d2d_svg_element_get_length(element, L"x", state.viewport.width, 0.0f),
                    d2d_svg_element_get_length(element, L"y", state.viewport.height, 0.0f));
        state.viewport.width = d2d_svg_element_get_length(element, L"width",
                state.viewport.width, state.viewport.width);
        state.viewport.height = d2d_svg_element_get_length(element, L"height",
                state.viewport.height, state.viewport.height);
        clip = (D2D1_RECT_F){0.0f, 0.0f, state.viewport.width, state.viewport.height};
        ID2D1DeviceContext6_SetTransform(drawer->context, &state.transform);
        ID2D1DeviceContext6_PushAxisAlignedClip(drawer->context, &clip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        d2d_svg_apply_viewbox(element, &state);
        d2d_svg_draw_children(drawer, element, &state);
        ID2D1DeviceContext6_PopAxisAlignedClip(drawer->context);
    }
    else if (!wcscmp(tag, L"g"))
        d2d_svg_draw_children(drawer, element, &state);
    else if (!wcscmp(tag, L"use"))
    {
        if (!(href = d2d_svg_element_get_attribute(element, L"href")) || *href != '#'
                || !(target = d2d_svg_element_find_by_id(drawer->document->root, href + 1)))
            return;
        d2d_svg_add_translation(&state, d2d_svg_element_get_length(element, L"x", state.viewport.width, 0.0f),
                d2d_svg_element_get_length(element, L"y", state.viewport.height, 0.0f));
        d2d_svg_draw_element(drawer, target, &state);
    }
    else if ((geometry = d2d_svg_create_shape_geometry(drawer, element, &state)))
    {
        d2d_svg_draw_geometry(drawer, geometry, &state);
        ID2D1Geometry_Release(geometry);
    }
}

void d2d_svg_document_draw(ID2D1DeviceContext6 *context, ID2D1SvgDocument *iface)
{
    struct d2d_svg_document *document;
    struct d2d_svg_draw_state state;
    D2D1_MATRIX_3X2_F transform;
    struct d2d_svg_drawer drawer;

    if (!iface || iface->lpVtbl != &d2d_svg_document_vtbl)
    {
        WARN("Invalid document %p.\n", iface);
        return;
    }
    document = impl_from_ID2D1SvgDocument(iface);
    if (!document->root)
        return;

    drawer.context = context;
    drawer.document = document;
    ID2D1DeviceContext6_GetFactory(context, &drawer.factory);
    ID2D1DeviceContext6_GetTransform(context, &transform);

    /* The SVG initial values: black fill, no stroke. */
    memset(&state, 0, sizeof(state));
    state.transform = transform;
    state.viewport = document->viewport_size;
    state.fill.enabled = TRUE;
    state.fill.color.a = 1.0f;
    state.color.a = 1.0f;
    state.opacity = state.fill_opacity = state.stroke_opacity = state.stroke_width = 1.0f;
    state.miter_limit = 4.0f;
    state.fill_rule = D2D1_FILL_MODE_WINDING;
    state.line_cap = D2D1_SVG_LINE_CAP_BUTT;
    state.line_join = D2D1_SVG_LINE_JOIN_MITER;
    state.visible = TRUE;

    d2d_svg_draw_element(&drawer, document->root, &state);

    ID2D1DeviceContext6_SetTransform(context, &transform);
    ID2D1Factory_Release(drawer.factory);
}
