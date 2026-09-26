"""Deterministic screen-pixel to UHID logical-coordinate mapping."""

from __future__ import annotations

from dataclasses import dataclass


@dataclass(frozen=True)
class Crop:
    """Displayed-orientation crop rectangle, right/bottom exclusive."""

    left: int = 0
    top: int = 0
    right: int | None = None
    bottom: int | None = None


@dataclass(frozen=True)
class PixelMapper:
    device_width: int = 1440
    device_height: int = 3200
    logical_max_x: int = 4095
    logical_max_y: int = 4095
    rotation: int = 0
    crop: Crop = Crop()

    def __post_init__(self) -> None:
        if self.device_width < 2 or self.device_height < 2:
            raise ValueError("device dimensions must be at least 2 pixels")
        if self.logical_max_x < 1 or self.logical_max_y < 1:
            raise ValueError("logical maxima must be positive")
        if self.rotation not in (0, 90, 180, 270):
            raise ValueError("rotation must be 0, 90, 180, or 270")
        width, height = self.display_size
        right = width if self.crop.right is None else self.crop.right
        bottom = height if self.crop.bottom is None else self.crop.bottom
        if not (0 <= self.crop.left < right <= width and
                0 <= self.crop.top < bottom <= height):
            raise ValueError("crop must be inside the displayed dimensions")

    @property
    def display_size(self) -> tuple[int, int]:
        if self.rotation in (90, 270):
            return self.device_height, self.device_width
        return self.device_width, self.device_height

    @property
    def crop_bounds(self) -> tuple[int, int, int, int]:
        width, height = self.display_size
        return (
            self.crop.left,
            self.crop.top,
            width if self.crop.right is None else self.crop.right,
            height if self.crop.bottom is None else self.crop.bottom,
        )

    @staticmethod
    def _scale(value: int, extent: int, logical_max: int) -> int:
        # Inclusive pixel endpoints map exactly to inclusive logical endpoints.
        if extent <= 1:
            return 0
        return (value * logical_max + (extent - 1) // 2) // (extent - 1)

    def map_pixel(self, x: int, y: int) -> tuple[int, int]:
        display_width, display_height = self.display_size
        left, top, right, bottom = self.crop_bounds
        if not (0 <= x < display_width and 0 <= y < display_height):
            raise ValueError("pixel is outside the displayed dimensions")
        if not (left <= x < right and top <= y < bottom):
            raise ValueError("pixel is outside the crop rectangle")

        crop_width = right - left
        crop_height = bottom - top
        # Convert displayed-orientation coordinates back to the device's
        # unrotated coordinate system. Rotation is clockwise display rotation.
        if self.rotation == 0:
            device_x = self._scale(x - left, crop_width, self.device_width - 1)
            device_y = self._scale(y - top, crop_height, self.device_height - 1)
        elif self.rotation == 90:
            device_x = self._scale(y - top, crop_height, self.device_width - 1)
            device_y = self.device_height - 1 - self._scale(
                x - left, crop_width, self.device_height - 1)
        elif self.rotation == 180:
            device_x = self.device_width - 1 - self._scale(
                x - left, crop_width, self.device_width - 1)
            device_y = self.device_height - 1 - self._scale(
                y - top, crop_height, self.device_height - 1)
        else:  # 270 clockwise
            device_x = self.device_width - 1 - self._scale(
                y - top, crop_height, self.device_width - 1)
            device_y = self._scale(x - left, crop_width, self.device_height - 1)

        logical_x = self._scale(device_x, self.device_width, self.logical_max_x)
        logical_y = self._scale(device_y, self.device_height, self.logical_max_y)
        return logical_x, logical_y
