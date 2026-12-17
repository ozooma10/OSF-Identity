package
{
    import flash.display.Graphics;
    import flash.display.MovieClip;
    import flash.text.TextField;
    import flash.text.TextFormat;

    // Shapes, colors and type taken from Starfield's own inventory, settings and chargen menus.
    public final class IdentityStyle
    {
        // Native font faces. Light sets titles and headings, label sets keys and captions,
        // body sets names and sentences, glyph draws controller buttons.
        public static const LIGHT:int = 0;
        public static const LABEL:int = 1;
        public static const BODY:int = 2;
        public static const GLYPH:int = 3;

        public static const TITLE_SIZE:Number = CONFIG::largeText ? 40 : 36;
        public static const TAB_SIZE:Number = CONFIG::largeText ? 32 : 28;
        public static const HEADING_SIZE:Number = CONFIG::largeText ? 25 : 21;
        public static const ROW_SIZE:Number = CONFIG::largeText ? 24 : 20;
        public static const VALUE_SIZE:Number = CONFIG::largeText ? 21 : 17;
        public static const CAPTION_SIZE:Number = CONFIG::largeText ? 19 : 16;
        public static const TAG_SIZE:Number = CONFIG::largeText ? 18 : 15;
        public static const GLYPH_SIZE:Number = 30;

        public static const PANEL:uint = 0x07131A;
        public static const FOOTER:uint = 0x040B10;
        public static const LINE:uint = 0x8A9599;
        public static const LINE_DIM:uint = 0x3A474E;

        // Native list rows are a translucent grey over the panel, not an opaque color.
        public static const ROW:uint = 0xB4C4CB;
        public static const ROW_ALPHA:Number = 0.18;
        public static const SEL_FILL:uint = 0xF1F2EC;
        public static const SEL_TEXT:uint = 0x08151C;
        public static const SEL_MUTED:uint = 0x3D4F58;

        public static const TEXT:uint = 0xF1F2EC;
        public static const MUTED:uint = 0xA3B1B8;
        public static const DIM:uint = 0x84949C;

        public static const INFO:uint = 0x7CC4DC;
        public static const WARN:uint = 0xE7B566;
        public static const WARN_ON_SEL:uint = 0x7A4B0C;
        public static const ERR:uint = 0xF07865;
        public static const ERR_ON_SEL:uint = 0x8F281A;

        public static function field(
            text:String,
            x:Number,
            y:Number,
            width:Number,
            height:Number,
            size:Number,
            color:uint,
            face:int = BODY,
            multiline:Boolean = false):TextField
        {
            var symbol:MovieClip;
            switch (face) {
                case LIGHT: symbol = new IdentityLightField(); break;
                case LABEL: symbol = new IdentityLabelField(); break;
                case GLYPH: symbol = new IdentityGlyphField(); break;
                default: symbol = new IdentityBodyField(); break;
            }
            var result:TextField = symbol.getChildAt(0) as TextField;
            symbol.removeChild(result);
            var format:TextFormat = new TextFormat();
            format.size = size;
            format.color = color;
            result.defaultTextFormat = format;
            result.textColor = color;
            result.multiline = multiline;
            result.wordWrap = multiline;
            setText(result, text);
            result.x = x;
            result.y = y;
            result.width = width;
            result.height = height;
            result.selectable = false;
            result.mouseEnabled = false;
            return result;
        }

        public static function setText(field:TextField, text:String):void
        {
            var format:TextFormat = field.defaultTextFormat;
            format.color = field.textColor;
            field.text = text == null ? "" : text;
            field.defaultTextFormat = format;
            field.setTextFormat(format);
        }

        public static function setColor(field:TextField, color:uint):void
        {
            if (field.textColor == color) return;
            field.textColor = color;
            var format:TextFormat = field.defaultTextFormat;
            format.color = color;
            field.defaultTextFormat = format;
            field.setTextFormat(format);
        }

        public static function align(field:TextField, alignment:String):void
        {
            var format:TextFormat = field.defaultTextFormat;
            format.align = alignment;
            field.defaultTextFormat = format;
            field.setTextFormat(format);
        }

        public static function centerLabel(field:TextField, height:Number):void
        {
            field.y = Math.round((height - field.textHeight) / 2) - 2;
        }

        private static function fits(field:TextField, maxHeight:Number):Boolean
        {
            return maxHeight > 0 ? field.textHeight <= maxHeight : field.textWidth <= field.width - 6;
        }

        // Fit a single line by width, or wrapped text by the supplied height.
        public static function fit(field:TextField, text:String, maxHeight:Number = 0):void
        {
            var value:String = text == null ? "" : text;
            setText(field, value);
            if (!value.length || fits(field, maxHeight)) return;
            var format:TextFormat = field.defaultTextFormat;
            var low:int = 0;
            var high:int = value.length - 1;
            var result:String = "...";
            while (low <= high) {
                var middle:int = (low + high) >>> 1;
                var end:int = middle;
                if (end > 0 && value.charCodeAt(end - 1) >= 0xD800 && value.charCodeAt(end - 1) <= 0xDBFF) --end;
                var candidate:String = value.substr(0, end) + "...";
                field.text = candidate;
                field.setTextFormat(format);
                if (fits(field, maxHeight)) {
                    result = candidate;
                    low = middle + 1;
                } else {
                    high = middle - 1;
                }
            }
            field.text = result;
            field.setTextFormat(format);
        }

        // Color is kept for problems. Everything in working order stays neutral.
        public static function statusColor(kind:int, onSelected:Boolean = false):uint
        {
            switch (kind) {
                case 2: return onSelected ? WARN_ON_SEL : WARN;
                case 3: return onSelected ? ERR_ON_SEL : ERR;
                default: return onSelected ? SEL_MUTED : MUTED;
            }
        }

        public static function rect(g:Graphics, x:Number, y:Number, w:Number, h:Number, color:uint, alpha:Number = 1):void
        {
            g.beginFill(color, alpha);
            g.drawRect(x, y, w, h);
            g.endFill();
        }

        // Row cell: translucent grey, or solid off-white when selected.
        public static function cell(g:Graphics, x:Number, y:Number, w:Number, h:Number, selected:Boolean, dimmed:Boolean = false):void
        {
            if (selected) rect(g, x, y, w, h, SEL_FILL, dimmed ? 0.72 : 1);
            else rect(g, x, y, w, h, ROW, dimmed ? ROW_ALPHA * 0.5 : ROW_ALPHA);
        }

        // The inventory marks a row by folding its top-left corner.
        public static function corner(g:Graphics, x:Number, y:Number, size:Number, color:uint):void
        {
            g.beginFill(color, 1);
            g.moveTo(x, y);
            g.lineTo(x + size, y);
            g.lineTo(x, y + size);
            g.lineTo(x, y);
            g.endFill();
        }

        public static function check(g:Graphics, cx:Number, cy:Number, color:uint):void
        {
            g.lineStyle(3, color, 1);
            g.moveTo(cx - 9, cy);
            g.lineTo(cx - 3, cy + 6);
            g.lineTo(cx + 10, cy - 7);
            g.lineStyle();
        }

        // Diagonal rail under the rotated menu title, as in the Settings menu.
        public static function hazardRail(g:Graphics, x:Number, top:Number, bottom:Number, width:Number):void
        {
            var thickness:Number = 23;
            // Counted up from the bottom so the last stripe meets the end of the list.
            for (var y:Number = bottom - width - thickness; y >= top; y -= 47) {
                g.beginFill(TEXT, 1);
                g.moveTo(x, y);
                g.lineTo(x + width, y + width);
                g.lineTo(x + width, y + width + thickness);
                g.lineTo(x, y + thickness);
                g.lineTo(x, y);
                g.endFill();
            }
        }
    }
}
