#include <gyldan/radix_map/types.h>

bool other_translation_unit() {
    return gyldan::radix_map::NodeWidth::standard() == gyldan::radix_map::Width64::value;
}
