import unittest

from pixel_mapping import Crop, PixelMapper


class PixelMappingTests(unittest.TestCase):
    def test_portrait_endpoints(self):
        mapper = PixelMapper()
        self.assertEqual(mapper.display_size, (1440, 3200))
        self.assertEqual(mapper.map_pixel(0, 0), (0, 0))
        self.assertEqual(mapper.map_pixel(1439, 3199), (4095, 4095))

    def test_rotation_corners(self):
        mapper = PixelMapper(rotation=90)
        self.assertEqual(mapper.display_size, (3200, 1440))
        self.assertEqual(mapper.map_pixel(0, 0), (0, 4095))
        self.assertEqual(mapper.map_pixel(3199, 0), (0, 0))
        self.assertEqual(mapper.map_pixel(0, 1439), (4095, 4095))
        self.assertEqual(mapper.map_pixel(3199, 1439), (4095, 0))

    def test_all_rotations_have_exact_endpoints(self):
        for rotation in (0, 90, 180, 270):
            mapper = PixelMapper(rotation=rotation)
            width, height = mapper.display_size
            points = ((0, 0), (width - 1, 0), (0, height - 1), (width - 1, height - 1))
            for x, y in points:
                mapped_x, mapped_y = mapper.map_pixel(x, y)
                self.assertGreaterEqual(mapped_x, 0)
                self.assertLessEqual(mapped_x, 4095)
                self.assertGreaterEqual(mapped_y, 0)
                self.assertLessEqual(mapped_y, 4095)

    def test_crop_endpoints(self):
        mapper = PixelMapper(crop=Crop(left=100, top=200, right=1340, bottom=3000))
        self.assertEqual(mapper.map_pixel(100, 200), (0, 0))
        self.assertEqual(mapper.map_pixel(1339, 2999), (4095, 4095))

    def test_invalid_pixels_and_crop(self):
        mapper = PixelMapper()
        with self.assertRaises(ValueError):
            mapper.map_pixel(1440, 0)
        with self.assertRaises(ValueError):
            PixelMapper(crop=Crop(left=0, top=0, right=1441, bottom=3200))


if __name__ == "__main__":
    unittest.main()
