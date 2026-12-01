#!/usr/bin/env python3
# coding: utf-8

# Copyright © 2015 Canonical Ltd.
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License version 3 as
# published by the Free Software Foundation.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <http://www.gnu.org/licenses/>.
#
# Authored by: Alexandros Frantzis <alexandros.frantzis@canonical.com>

import argparse
import sys
from PIL import Image

def premultiply(image):
    pixels = image.load()
    for i in range(image.size[0]):
        for j in range(image.size[1]):
            orig = pixels[i,j]
            m = orig[3] / 255.0
            pixels[i,j] = (int(orig[0] * m) , int(orig[1] * m), int(orig[2] * m), orig[3])

def tocstring(data):
    result = ''
    line_chars = 0
    line_limit = 80

    for c in data:
        if line_chars == 0:
            result += '    "'

        s = '\\%o' % c
        result += s
        line_chars += len(s)

        if line_chars >= line_limit:
            result += '"\n'
            line_chars = 0

    if line_chars != 0:
        result += '"'

    return result

def bytes_per_pixel(image):
    if image.mode == 'RGBA':
        return 4
    elif image.mode == 'RGB':
        return 3
    else:
        raise "Unsupported image mode %s" % image.mode

def export(image, variable_name):
    image_info = (image.size[0], image.size[1], bytes_per_pixel(image))
    print("static const struct {")
    print("    unsigned int width;")
    print("    unsigned int height;")
    print("    unsigned int bytes_per_pixel; /* 3:RGB, 4:RGBA */")
    print("    unsigned char pixel_data[%d * %d * %d + 1];" % image_info)
    print("} %s = {" % variable_name)
    print("    %d, %d, %d," % image_info)
    print(tocstring(image.tobytes()))
    print("};")

parser = argparse.ArgumentParser(
    usage="%(prog)s [--premultiply-alpha] PNGFILE VARNAME > HEADER_FILE",
    description="Convert a PNG image to an embeddable C/C++ header file")
parser.add_argument(
    "pngname", help="image to transform (technically any file support by PIL)")
parser.add_argument(
    "varname", help="variable name in output")
parser.add_argument(
    "--premultiply-alpha",
    help="whether to premultiply color with alpha channel or not (See "
         "https://apoorvaj.io/alpha-compositing-opengl-blending-and-premultiplied-alpha/#premultiplied-alpha"
         ")",
    action="store_true"
)
args = parser.parse_args()

image_filename = args.pngname
variable_name = args.varname

image = Image.open(image_filename)
if image.mode == 'RGBA' and args.premultiply_alpha:
    premultiply(image)
export(image, variable_name)
