#ifndef DBL_SCENE_VIEWPORT
#define DBL_SCENE_VIEWPORT

// Inclusive coordinates of the first and last pixel centers in the viewport.
int4 SceneTexelBounds(float4 viewport) {
    return int4(int2(ceil(viewport.xy-.5)),int2(ceil(viewport.xy+viewport.zw-.5))-1);
}

#endif
