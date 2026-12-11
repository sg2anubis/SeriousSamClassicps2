#pragma once

struct CameraTransform;
struct DrawSurface;
enum class RoomDepth;

void BeginCourtyardCapture(float viewX, float viewY);
void EndCourtyardCapture();
void CaptureCourtyardSurface(const CameraTransform& camera, const DrawSurface& surface,
                             RoomDepth layer, bool ramp);
