/* What a character's items are, in a few words (docs/design.md section 138): the game has no names for
 * them, only its own numbers. These were written for this project by looking at each item as the game
 * draws it in the dressing room; they come from no other list. A character without an entry here shows
 * the numbers alone. Included by card_editor.c only. */
#ifndef VF4FT_CARD_ITEM_TEXTS_H
#define VF4FT_CARD_ITEM_TEXTS_H

#include <stddef.h>

typedef struct { unsigned char chara, item; const char *text; } card_item_entry;

static const card_item_entry card_item_texts[] = {
    /* Sarah (character 1): head */
    { 1, 1, "short bob haircut" },
    { 1, 2, "long straight hair, worn down" },
    { 1, 3, "leopard-print cowboy hat" },
    { 1, 4, "headphones" },
    { 1, 5, "gray cap, hair in a braid" },
    { 1, 6, "long wavy pale blond hair" },
    { 1, 7, "pink bandana over curly hair" },
    { 1, 8, "ponytail with a small hair clip" },
    { 1, 9, "straight chin-length hair" },
    { 1, 10, "bunny ears" },
    { 1, 11, "toy dog lying on the head" },
    { 1, 12, "shaggy layered hair" },
    { 1, 13, "short spiky updo" },
    { 1, 14, "hair down, with cat ears" },
    { 1, 15, "witch hat" },
    { 1, 16, "Santa hat" },
    { 1, 17, "pumpkin hat" },
    { 1, 18, "crown, hair down" },
    { 1, 101, "pharaoh mask" },
    { 1, 102, "yellow eye mask" },
    { 1, 103, "red boxing headgear" },
    { 1, 104, "patterned head wrap and white face paint" },
    /* face */
    { 1, 31, "orange-tinted sunglasses" },
    { 1, 32, "green striped drop earrings" },
    { 1, 33, "purple sunglasses" },
    { 1, 34, "green-tinted round glasses" },
    { 1, 35, "hoop earrings with a green drop" },
    { 1, 36, "silver apple-shaped earrings" },
    { 1, 37, "purple star earrings" },
    { 1, 38, "small red drop earrings" },
    { 1, 39, "silver disc earrings" },
    { 1, 40, "gold hoop earrings" },
    { 1, 41, "red-framed glasses" },
    { 1, 42, "green-framed glasses" },
    { 1, 43, "silver anchor earrings" },
    { 1, 44, "narrow light blue sunglasses" },
    { 1, 45, "purple eye shadow" },
    { 1, 46, "thin gold-rimmed glasses" },
    { 1, 47, "long silver spiral earrings" },
    { 1, 48, "makeup: blush and red lips" },
    { 1, 49, "dark aviator sunglasses" },
    { 1, 166, "pink star painted on the cheek" },
    /* upper body */
    { 1, 51, "red wristband" },
    { 1, 52, "gold spiked necklace" },
    { 1, 53, "gold bangle on the arm" },
    { 1, 54, "gold bead bracelets" },
    { 1, 55, "gold bangles on both wrists" },
    { 1, 56, "silver studded bracelets" },
    { 1, 57, "black wrist cuff with a silver emblem" },
    { 1, 58, "bracelet of bullets" },
    { 1, 59, "leopard-print wristband" },
    { 1, 60, "silver star pendant" },
    { 1, 61, "pink heart pendant" },
    { 1, 62, "green jewel necklace" },
    { 1, 63, "gold pendant necklace" },
    { 1, 64, "brown bead necklace" },
    { 1, 65, "green pendant on a cord" },
    { 1, 66, "fine chain necklace" },
    { 1, 67, "silver cross pendant" },
    { 1, 68, "necklace with a yellow gem" },
    { 1, 69, "white angel wings" },
    { 1, 70, "black bat wings" },
    { 1, 71, "wide gold collar necklace" },
    { 1, 72, "big bear on the back" },
    { 1, 73, "white bear backpack" },
    { 1, 74, "squirrel on the shoulder" },
    { 1, 75, "blue rabbit on the shoulder" },
    { 1, 76, "small gray animal on the shoulder" },
    { 1, 77, "tiger toy clinging to the arm" },
    { 1, 78, "panda backpack" },
    { 1, 79, "small bird on the shoulder" },
    { 1, 80, "wide gold bracelet" },
    { 1, 161, "white owl on the shoulder" },
    { 1, 162, "yellow butterflies flying around" },
    { 1, 163, "open neckline" },
    { 1, 164, "magic staff on the back" },
    { 1, 165, "fishnet arm covers" },
    { 1, 167, "white boxing gloves" },
    { 1, 168, "blue hedgehog toy on the shoulder" },
    { 1, 169, "fishing rod on the back" },
    { 1, 170, "gold trophy on the back" },
    { 1, 171, "green winged capsule flying overhead" },
    { 1, 172, "small figure flying overhead" },
    /* lower body */
    { 1, 81, "thigh holster" },
    { 1, 82, "knife strapped to the boot" },
    { 1, 83, "coiled whip on the hip" },
    { 1, 84, "baton on the hip" },
    { 1, 85, "silver studded belt" },
    { 1, 86, "yellow rope belt" },
    { 1, 87, "waist bag at the back" },
    { 1, 88, "fur leg covers" },
    { 1, 89, "weasel toy on the hip" },
    { 1, 90, "pale toy animal with a striped tail on the hip" },
    { 1, 91, "dolphin toy at the back" },
    { 1, 92, "black-and-white cat toy hanging from the hip" },
    { 1, 93, "black cat toy on the hip" },
    { 1, 94, "white rabbit toy on the hip" },
    { 1, 95, "white monkey toy hanging at the knee" },
    { 1, 96, "bee toy hanging from the hip" },
    { 1, 97, "red sarong around the hips" },
    { 1, 98, "black bushy tail" },
    { 1, 100, "glowing light at the foot" },
};

static const char *card_item_text(int chara, int item)
{
    for (size_t i = 0; i < sizeof card_item_texts / sizeof card_item_texts[0]; i++)
        if (card_item_texts[i].chara == chara && card_item_texts[i].item == item)
            return card_item_texts[i].text;
    return NULL;
}

#endif
