/* The card editor's rows: see card_editor.h. */
#include "card_editor.h"
#include "card_item_texts.h"

#include <string.h>

const char *const ced_tab_names[CED_TABS] = { "Card", "Costume 1", "Costume 2" };

void ced_open(card_editor *e, const Uint8 *card, int fresh)
{
    SDL_zerop(e);
    card_fields_get(card, &e->f);
    e->f0 = e->f;
    e->fresh = fresh;
    e->items_chara = -1;
}

void ced_items(card_editor *e, int chara, const Uint8 *ok)
{
    e->items_chara = -1;
    if (!ok)
        return;
    int any = 0;
    for (int i = 0; i < CED_ITEMS_SIZE; i++)
        any |= ok[i];
    if (!any)
        return;
    memcpy(e->items_ok, ok, sizeof e->items_ok);
    memcpy(e->items_cover, ok + sizeof e->items_ok, sizeof e->items_cover);
    e->items_chara = chara;
}

/* the slot's list when the game's lists are for the card's character, else NULL */
static const Uint8 *slot_list(const card_editor *e, int set, int slot)
{
    return e->items_chara == e->f.chara ? e->items_ok[set][slot] : NULL;
}

static int in_list(const Uint8 *l, int n)
{
    return n > 0 && n <= CARD_ITEMS && (l[n >> 3] >> (n & 7) & 1);
}

/* an item's number in its slot's list, from 1 (0: not in it) */
static int list_at(const Uint8 *l, int n)
{
    int at = 0;
    if (!in_list(l, n))
        return 0;
    for (int k = 1; k <= n; k++)
        at += in_list(l, k);
    return at;
}

/* Why the game leaves a slot off although its item is the slot's own, as rob_items_setup goes through the
 * four: slot 2 with an item in slot 1 that says so (it covers the face), and the second of the two items
 * the game wears only one of (its numbers 80 and 100). *with: the other slot. Only with the game's lists. */
enum { LEFT_NOT, LEFT_COVERED, LEFT_PAIR };
static int slot_left_off(const card_editor *e, int set, int slot, int *with)
{
    const card_fields *f = &e->f;
    int covered = in_list(e->items_ok[set][0], f->equip[set][0]) && in_list(e->items_cover[set], f->equip[set][0]);
    if (with)
        *with = 0;
    if (slot == 1 && covered)
        return LEFT_COVERED;
    int v = f->equip[set][slot];
    if ((v == 80 || v == 100) && in_list(e->items_ok[set][slot], v))
        for (int j = 0; j < slot; j++) {
            int o = f->equip[set][j];
            if ((o == 80 || o == 100) && in_list(e->items_ok[set][j], o) && !(j == 1 && covered)) {
                if (with)
                    *with = j;
                return LEFT_PAIR;
            }
        }
    return LEFT_NOT;
}

int ced_rows(const card_editor *e)
{
    return e->tab == 0 ? CED_CARD_ROWS : CED_COSTUME_ROWS;
}

void ced_tab_to(card_editor *e, int t)
{
    e->tab = (t % CED_TABS + CED_TABS) % CED_TABS;
    e->row = e->top = 0;
}

void ced_move(card_editor *e, int d)
{
    int n = ced_rows(e);
    e->row = ((e->row + d) % n + n) % n;
}

int ced_move_row(const card_editor *e, int *version)
{
    if (e->tab != 0 || (e->row != CED_MOVE_A && e->row != CED_MOVE_B))
        return -1;
    *version = e->f.move[e->row - CED_MOVE_A] & 1;
    return e->row - CED_MOVE_A;
}

int ced_on_name(const card_editor *e)
{
    return e->tab == 0 && e->row == CED_NAME;
}

int ced_changed(const card_editor *e)
{
    return memcmp(&e->f, &e->f0, sizeof e->f) != 0;
}

void ced_undo(card_editor *e)
{
    e->f = e->f0;
}

/* the games a card can be given: Left and Right go to the next of these */
static const int plays[] = { 1, 10, 50, 100, 200, 300, 400, CARD_PLAYS };

void ced_change(card_editor *e, int d)
{
    card_fields *f = &e->f;
    if (e->tab == 0) {
        switch (e->row) {
        case CED_CHARA:
            do
                f->chara = (f->chara + d + CARD_CHARAS) % CARD_CHARAS;
            while (f->chara == CARD_NOT_A_PLAYER);
            break;
        case CED_RANK:
            /* a rank above the titles the game gives is left only by going down */
            if (f->level > CARD_TOP_TITLE)
                f->level = d < 0 ? CARD_TOP_TITLE : f->level;
            else
                f->level = (f->level + d + CARD_TOP_TITLE + 1) % (CARD_TOP_TITLE + 1);
            break;
        case CED_MOVE_A:
        case CED_MOVE_B:
            f->move[e->row - CED_MOVE_A] ^= 1;
            break;
        case CED_PLAYS: {
            int n = (int)SDL_arraysize(plays), v = f->plays_left, to = -1;
            for (int i = 0; i < n && to < 0; i++)
                if (d > 0 && plays[i] > v)
                    to = plays[i];
            for (int i = n - 1; i >= 0 && to < 0; i--)
                if (d < 0 && plays[i] < v)
                    to = plays[i];
            f->plays_left = to >= 0 ? to : d > 0 ? plays[0] : plays[n - 1];
            break;
        }
        case CED_ITEMS: {
            /* every item, none, as the card had them (when that is neither) */
            static const Uint8 all[8] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff }, none[8] = { 0 };
            const Uint8 *ways[3] = { all, none, e->f0.items };
            int n = memcmp(e->f0.items, all, 8) && memcmp(e->f0.items, none, 8) ? 3 : 2, at = 0;
            for (int i = 0; i < n; i++)
                if (!memcmp(f->items, ways[i], 8))
                    at = i;
            memcpy(f->items, ways[(at + d + n) % n], 8);
            break;
        }
        }
        return;
    }
    int c = e->tab - 1, r = e->row;
    if (r < CED_HAIR)
        f->color[c][r] = (f->color[c][r] + d + CARD_COLORS + 1) % (CARD_COLORS + 1);
    else if (r == CED_HAIR)
        f->hair[c] = (f->hair[c] + d + CARD_HAIRS + 1) % (CARD_HAIRS + 1);
    else if (r == CED_EYES)
        f->eye[c] = (f->eye[c] + d + CARD_EYES + 1) % (CARD_EYES + 1);
    else {
        /* with the game's list: the next item of this slot that would be worn, by way of Empty; a slot the
         * game leaves off stays as it is */
        int slot = r - CED_SLOT;
        const Uint8 *l = slot_list(e, c, slot);
        int v = f->equip[c][slot];
        if (l && slot_left_off(e, c, slot, NULL) == LEFT_COVERED)
            return;
        for (int k = 0; k <= CARD_ITEMS; k++) {
            v = (v + d + CARD_ITEMS + 1) % (CARD_ITEMS + 1);
            if (!l || !v)
                break;
            f->equip[c][slot] = (Uint8)v;
            if (in_list(l, v) && !slot_left_off(e, c, slot, NULL))
                break;
        }
        f->equip[c][slot] = (Uint8)v;
    }
}

void ced_row(const card_editor *e, int i, ui_row *r, char *v, size_t n, const char **about)
{
    SDL_zerop(r);
    r->kind = UI_ROW_CHOICE;
    r->value = v;
    const card_fields *f = &e->f;
    if (e->tab == 0) {
        switch (i) {
        case CED_NAME:
            r->label = "Ring name";
            r->kind = UI_ROW_TEXT;
            card_name_text(f->name, v, n);
            if (!v[0])
                SDL_strlcpy(v, "None", n);
            *about = "The name the game shows for the player, up to 20 letters, numbers and marks. A cabinet's "
                     "cards had it set on VF.NET; a card with none shows the game's own text instead. Press A or "
                     "Enter to type it.";
            break;
        case CED_CHARA:
            r->label = "Character";
            SDL_strlcpy(v, card_chara_names[f->chara], n);
            *about = "A card is one character's: with it in, the game picks that character at the select "
                     "screen. Items are numbered per character, so the worn items mean other items for another "
                     "one.";
            break;
        case CED_RANK:
            r->label = "Rank";
            card_rank_text(f->level, v, n);
            if (f->level > CARD_TOP_RANK)
                *about = "A title above 10th dan, given only over a cabinet's network. Without it the game shows the "
                         "title but never changes it. Ranks below 10th dan move with your matches.";
            else
                *about = "From 10th kyu to 10th dan, then the titles a cabinet gave only over its network "
                         "(Tsuwamono to Haoh). A new rank starts with no progress toward the next.";
            break;
        case CED_MOVE_A:
        case CED_MOVE_B: {
            int b = i - CED_MOVE_A;
            r->label = b ? "Move B" : "Move A";
            SDL_snprintf(v, n, "Version %d", f->move[b] + 1);
            *about = b ? "Every character but Dural has two commands, A and B, with a choice of two moves, once "
                         "made on VF.NET. The fighter plays the one chosen. In a match the game shows B1 or B2."
                       : "Every character but Dural has two commands, A and B, with a choice of two moves, once "
                         "made on VF.NET. The fighter plays the one chosen. In a match the game shows A1 or A2.";
            break;
        }
        case CED_PLAYS:
            r->label = "Games left";
            SDL_snprintf(v, n, f->plays_left ? "%d" : "None (used up)", f->plays_left);
            *about = "How many more games the card plays: each game takes one, and at none the card is used up. "
                     "A new card has 500.";
            break;
        case CED_ITEMS: {
            r->label = "Items owned";
            int k = 0;
            for (int b = 0; b < 64; b++)
                k += f->items[b / 8] >> (b & 7) & 1;
            SDL_snprintf(v, n, k == 64 ? "All" : k == 0 ? "None" : "%d of 64", k);
            *about = "The items the card has won, which the game's own item screens offer. A ready card has all "
                     "of them.";
            break;
        }
        }
        return;
    }
    int c = e->tab - 1;
    static const char *const color_labels[4] = { "Color, part 1", "Color, part 2", "Color, part 3",
                                                 "Color, part 4" };
    /* the game's own slots (its item test calls them ATAM, FACE, JOHA and KAHA) */
    static const char *const slot_labels[4] = { "Head item", "Face item", "Upper body item", "Lower body item" };
    int val;
    if (i < CED_HAIR) {
        r->label = color_labels[i];
        val = f->color[c][i];
        *about = "The costume's colors, four parts: each its own color, or one of 19 others as a cabinet's "
                 "customize screen gave them.";
    } else if (i == CED_HAIR) {
        r->label = "Hair color";
        val = f->hair[c];
        *about = "The hair: its own color, or one of 2 others.";
    } else if (i == CED_EYES) {
        r->label = "Eye color";
        val = f->eye[c];
        *about = "The eyes: their own color, or one of 3 others.";
    } else {
        r->label = slot_labels[i - CED_SLOT];
        val = f->equip[c][i - CED_SLOT];
        const Uint8 *l = slot_list(e, c, i - CED_SLOT);
        if (!l) {
SDL_snprintf(v, n, val ? "Item %d" : "Empty", val);
            *about = "An item the character wears, by the game's number in the character's list (1 to 199), or "
                     "none. Each number belongs to one of the four places and shows nothing in another. Hold "
                     "Left or Right to go faster.";
            return;
        }
        int slot = i - CED_SLOT, count = 0, at = list_at(l, val), with = 0;
        for (int k = 1; k <= CARD_ITEMS; k++)
            count += in_list(l, k);
        static char text[4][340];       /* a slot row its own: the rows are all read before one is shown */
        static const char *const part[4] = { "head", "face", "upper body", "lower body" };
        char *t = text[slot];
        int left = slot_left_off(e, c, slot, &with);
        const char *what = at ? card_item_text(f->chara, val) : NULL;
        v[0] = 0;
        if (left == LEFT_COVERED) {
            /* blank and greyed: nothing can be worn here now */
            const char *by = card_item_text(f->chara, f->equip[c][0]);
            r->off = 1;
            SDL_snprintf(t, sizeof text[0], "Not available now: head item %d%s%s%s covers the face, and the game "
                         "wears no face item with it. Choose another head item, or Empty, to use this one.",
                         list_at(e->items_ok[c][0], f->equip[c][0]), by ? " (" : "", by ? by : "", by ? ")" : "");
        } else if (left == LEFT_PAIR) {
            r->off = 1;
            SDL_snprintf(t, sizeof text[0], "Not worn now: %s item %d and %s item %d are two the game wears "
                         "only one of, and the first of them is the one. Left or Right here chooses another.",
                         part[slot], at, part[with], list_at(e->items_ok[c][with], f->equip[c][with]));
        } else if (at) {
            SDL_snprintf(v, n, "Item %d", at);
            if (what)
                SDL_snprintf(t, sizeof text[0], "Item %d of %d: %s. One %s item is worn at a time; most take the "
                             "place of the costume's own piece. (The game's number: %d.)",
                             at, count, what, part[slot], val);
            else
                SDL_snprintf(t, sizeof text[0], "Item %d of the %d %s items this character has, one at a time. "
                             "Most take the place of the costume's own piece. (The game's number: %d.)",
                             at, count, part[slot], val);
        } else {
            SDL_snprintf(v, n, "Empty");
            if (val)
                SDL_snprintf(t, sizeof text[0], "Nothing is worn here: the card has the game's number %d in this "
                             "slot, which is another slot's item or none. Left and Right go through the %d %s "
                             "items.", val, count, part[slot]);
            else
                SDL_snprintf(t, sizeof text[0], "No %s item. This character has %d of them, worn one at a time: "
                             "Left and Right go through them.", part[slot], count);
        }
        *about = t;
        return;
    }
    SDL_snprintf(v, n, val ? "Color %d" : "Its own", val);
}

const char *ced_note(const card_editor *e)
{
    return e->fresh ? "Saving makes it a ready card." : ced_changed(e) ? "Changed: Back asks whether to save it." : NULL;
}

void ced_name_text(const card_editor *e, char *out, size_t n)
{
    char t[44];
    card_name_text(e->f.name, t, sizeof t);
    SDL_strlcpy(out, SDL_strchr(t, '?') ? "" : t, n);     /* a name not in ASCII: anew */
}

void ced_name_set(card_editor *e, const char *t)
{
    while (*t == ' ')
        t++;
    size_t n = strlen(t);
    while (n && t[n - 1] == ' ')
        n--;
    memset(e->f.name, 0, sizeof e->f.name);
    memcpy(e->f.name, t, SDL_min(n, sizeof e->f.name));
}

int ced_name_char(int c, size_t len)
{
    return c >= 0x20 && c < 0x7f && len < CARD_NAME_LEN;
}

int ced_editable(const card_view *v, int file)
{
    if (file == 0)
        return 1;
    return file > 0 && (v->blank || (v->format == 4 && v->header_ok && v->body_ok && v->chara != CARD_NOT_A_PLAYER));
}
