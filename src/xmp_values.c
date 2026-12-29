#include "xmp_internal.h"

#include <stdlib.h>
#include <string.h>

void xmp_archive_page_free(xmp_archive_page *page)
{
    if (!page) {
        return;
    }
    if (page->items) {
        for (size_t i = 0; i < page->count; i++) {
            free(page->items[i].with_jid);
            free(page->items[i].body);
            free(page->items[i].stanza.data);
        }
        free(page->items);
    }
    memset(page, 0, sizeof(*page));
}

void xmp_room_free(xmp_room *room)
{
    if (!room) {
        return;
    }
    free(room->jid);
    free(room->archive);
    free(room->subject);
    memset(room, 0, sizeof(*room));
}

void xmp_room_list_free(xmp_room_list *list)
{
    if (!list) {
        return;
    }
    if (list->items) {
        for (size_t i = 0; i < list->count; i++) {
            xmp_room_free(&list->items[i]);
        }
        free(list->items);
    }
    memset(list, 0, sizeof(*list));
}

void xmp_room_fields_free(xmp_room_fields *fields)
{
    if (!fields) {
        return;
    }
    if (fields->items) {
        for (size_t i = 0; i < fields->count; i++) {
            free(fields->items[i].var);
            free(fields->items[i].value);
        }
        free(fields->items);
    }
    memset(fields, 0, sizeof(*fields));
}

void xmp_string_list_free(xmp_string_list *list)
{
    if (!list) {
        return;
    }
    if (list->items) {
        for (size_t i = 0; i < list->count; i++) {
            free(list->items[i]);
        }
        free(list->items);
    }
    memset(list, 0, sizeof(*list));
}

void xmp_affiliation_list_free(xmp_affiliation_list *list)
{
    if (!list) {
        return;
    }
    if (list->items) {
        for (size_t i = 0; i < list->count; i++) {
            free(list->items[i].jid);
            free(list->items[i].reserved_nick);
        }
        free(list->items);
    }
    memset(list, 0, sizeof(*list));
}

void xmp_role_list_free(xmp_role_list *list)
{
    if (!list) {
        return;
    }
    if (list->items) {
        for (size_t i = 0; i < list->count; i++) {
            free(list->items[i].jid);
        }
        free(list->items);
    }
    memset(list, 0, sizeof(*list));
}

void xmp_orphan_list_free(xmp_orphan_list *list)
{
    if (!list) {
        return;
    }
    if (list->items) {
        for (size_t i = 0; i < list->count; i++) {
            free(list->items[i].room);
            free(list->items[i].archive);
        }
        free(list->items);
    }
    memset(list, 0, sizeof(*list));
}

void xmp_graft_result_free(xmp_graft_result *result)
{
    if (!result) {
        return;
    }
    free(result->target);
    memset(result, 0, sizeof(*result));
}

void xmp_mam_prefs_free(xmp_mam_prefs *prefs)
{
    if (!prefs) {
        return;
    }
    xmp_string_list_free(&prefs->always);
    xmp_string_list_free(&prefs->never);
    memset(prefs, 0, sizeof(*prefs));
}

void xmp_roster_item_free(xmp_roster_item *item)
{
    if (!item) {
        return;
    }
    free(item->jid);
    free(item->name);
    if (item->groups) {
        for (size_t i = 0; i < item->group_count; i++) {
            free(item->groups[i]);
        }
        free(item->groups);
    }
    memset(item, 0, sizeof(*item));
}

void xmp_roster_items_free(xmp_roster_items *items)
{
    if (!items) {
        return;
    }
    if (items->items) {
        for (size_t i = 0; i < items->count; i++) {
            xmp_roster_item_free(&items->items[i]);
        }
        free(items->items);
    }
    memset(items, 0, sizeof(*items));
}
