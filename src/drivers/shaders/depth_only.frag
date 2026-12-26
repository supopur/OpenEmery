#version 450
// Depth pre-pass of the opaque surfaces: depth alone. Every colour target is masked, so the GPU runs no
// fragment work (and fills depth at its double rate); the main pass then shades each pixel once and
// writes the distance.

void main() {
}
