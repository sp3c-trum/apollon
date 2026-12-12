#include "queue_logic.h"

#include <glib.h>

queue_drop_result queue_logic_drop(int64_t drag_version, int64_t from, int64_t count,
                                   int64_t version, int64_t index, int64_t length, int64_t before,
                                   int64_t *to)
{
    if (drag_version != version || count < 1 || from <= index || from + count > length ||
        before <= index || before > length)
        return QUEUE_DROP_CANCEL;
    if (before >= from && before <= from + count)
        return QUEUE_DROP_NONE;
    if (to != NULL)
        *to = before > from ? before - count : before;
    return QUEUE_DROP_MOVE;
}

bool queue_logic_step(int64_t from, int64_t count, int delta, int64_t index, int64_t length,
                      int64_t *to)
{
    if (count < 1 || from <= index || from + count > length || (delta != -1 && delta != 1))
        return false;
    if (delta < 0 && from - 1 <= index)
        return false;
    if (delta > 0 && from + count >= length)
        return false;
    if (to != NULL)
        *to = from + delta;
    return true;
}

bool queue_logic_clear_range(int64_t index, int64_t length, int64_t *from, int64_t *count)
{
    const int64_t first = index < 0 ? 0 : index + 1;
    if (first >= length)
        return false;
    if (from != NULL)
        *from = first;
    if (count != NULL)
        *count = length - first;
    return true;
}

size_t queue_logic_undo_plan(const int64_t *positions, const bool *marks, size_t count,
                             queue_undo_step **steps)
{
    *steps = NULL;
    if (positions == NULL || count == 0)
        return 0;
    queue_undo_step *out = g_new0(queue_undo_step, count);
    size_t n = 0;
    for (size_t i = 0; i < count;) {
        const bool mark = marks != NULL && marks[i];
        size_t j = i + 1;
        while (j < count && positions[j] == positions[j - 1] + 1 &&
               (marks != NULL && marks[j]) == mark)
            j++;
        out[n++] =
            (queue_undo_step){.position = positions[i], .start = i, .count = j - i, .next = mark};
        i = j;
    }
    *steps = out;
    return n;
}
