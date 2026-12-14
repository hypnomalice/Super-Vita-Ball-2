/* Restrict the native evaluator to the interval it would find by walking
 * the sorted channel from the beginning. Keep the original easing, tangent
 * arithmetic and endpoint handling, including exact internal key times. */
static float stage_curve_value(float time, int count, struct StageKeyframe *keys)
{
    if (count < 16 || !(time > keys[0].time && time < keys[count-1].time))
        return evaluate_stagedef_keyframe(time, count, keys);

    int lo = 1, hi = count - 1;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (keys[mid].time > time) hi = mid;
        else lo = mid + 1;
    }
    /* At an exact interior key, a two-key slice would take the endpoint
     * shortcut. Include the preceding key, or fall back on repeated times. */
    if (keys[lo-1].time == time) {
        if (lo < 2 || keys[lo-2].time >= time)
            return evaluate_stagedef_keyframe(time, count, keys);
        return evaluate_stagedef_keyframe(time, 3, keys + lo - 2);
    }
    return evaluate_stagedef_keyframe(time, 2, keys + lo - 1);
}
