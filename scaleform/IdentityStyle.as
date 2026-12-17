package
{
    import flash.display.Graphics;
    import flash.display.MovieClip;
    import flash.text.TextField;
    import flash.text.TextFormat;

    public final class IdentityStyle
    {
        public static const TAB_SIZE:Number = CONFIG::largeText ? 28 : 23;
        public static const DETAIL_TITLE_SIZE:Number = CONFIG::largeText ? 34 : 28;
        public static const ROW_TITLE_SIZE:Number = CONFIG::largeText ? 23 : 20;
        public static const BODY_SIZE:Number = CONFIG::largeText ? 20 : 17;
        public static const SUB_SIZE:Number = CONFIG::largeText ? 18 : 15;
        public static const SECTION_SIZE:Number = CONFIG::largeText ? 17 : 15;
        public static const SMALL_SIZE:Number = CONFIG::largeText ? 16 : 13;

        // Calm dark-slate palette inspired by minimalist 3D character selector
        public static const SIDEBAR_BG:uint = 0x0C0F13;
        public static const ROW_HOVER:uint = 0x161B21;
        public static const ROW_SELECTED:uint = 0x1E252E;
        public static const CARD_BG:uint = 0x12171D;
        public static const BORDER:uint = 0x252C34;
        public static const BORDER_STRONG:uint = 0x3A4552;
        public static const SCROLL_TRACK:uint = 0x1C2127;
        public static const SCROLL_THUMB:uint = 0xB8C0C8;

        public static const TEXT:uint = 0xF2F4F7;
        public static const MUTED:uint = 0x8F99A3;
        public static const DIM:uint = 0x67727D;

        public static const INFO:uint = 0x7EB4E2;      // soft cool blue ("2 packs")
        public static const WARN:uint = 0xE5B567;      // soft warm amber ("can't load")
        public static const OK:uint = 0x9BC98C;        // soft green ("Active")
        public static const ERR:uint = 0xE87A6D;       // soft coral red

        public static const AVATAR_BG:uint = 0x262C33;
        public static const AVATAR_SKIN_TONES:Array = [0xD9B69E, 0xC69A7B, 0x8E654B, 0xDFC1AB, 0xAD7D5E, 0xC9A489];
        public static const AVATAR_HAIR_TONES:Array = [0x9D5B34, 0x2B282A, 0x3D322B, 0xB8874B, 0x563A2A, 0x7D422A];

        public static function field(
            text:String,
            x:Number,
            y:Number,
            width:Number,
            height:Number,
            size:Number,
            color:uint,
            multiline:Boolean = false):TextField
        {
            var result:TextField;
            if (CONFIG::previewMode) {
                result = new TextField();
                var previewFormat:TextFormat = new TextFormat("_sans", size, color);
                result.defaultTextFormat = previewFormat;
            } else {
                var symbol:MovieClip = new IdentityBodyField();
                result = symbol.getChildAt(0) as TextField;
                symbol.removeChild(result);
                var format:TextFormat = new TextFormat();
                format.size = size;
                format.color = color;
                result.defaultTextFormat = format;
            }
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

        public static function statusColor(kind:int):uint
        {
            switch (kind) {
                case 1: return OK;
                case 2: return WARN;
                case 3: return ERR;
                case 5: return INFO;
                default: return MUTED;
            }
        }

        // Clean minimalist portrait icon matching the calm sidebar aesthetic.
        public static function drawAvatar(g:Graphics, x:Number, y:Number, size:Number, style:int, hue:int):void
        {
            g.beginFill(AVATAR_BG);
            g.drawRoundRect(x, y, size, size, 6, 6);
            g.endFill();

            var cx:Number = x + size * 0.5;
            if (style == 4) {
                // Pack icon: clean stacked layers silhouette
                g.beginFill(0x7B8A99);
                g.drawRoundRect(x + 11, y + 12, size - 22, 7, 2, 2);
                g.endFill();
                g.beginFill(INFO);
                g.drawRoundRect(x + 11, y + 22, size - 22, 7, 2, 2);
                g.endFill();
                g.beginFill(0x556270);
                g.drawRoundRect(x + 11, y + 32, size - 22, 7, 2, 2);
                g.endFill();
                return;
            }

            var isAttention:Boolean = (style == 3);
            var hIdx:int = ((hue % 6) + 6) % 6;
            var skin:uint = isAttention ? 0x8F959C : uint(AVATAR_SKIN_TONES[hIdx]);
            var hair:uint = isAttention ? 0x6E757D : uint(AVATAR_HAIR_TONES[hIdx]);
            var shirt:uint = isAttention ? 0x454C54 : 0x39434F;

            // Shoulders
            g.beginFill(shirt);
            g.drawRoundRect(cx - 14, y + 31, 28, 15, 10, 10);
            g.endFill();

            // Hair back (for female silhouette)
            if (style == 1) {
                g.beginFill(hair);
                g.drawRoundRect(cx - 11, y + 10, 22, 22, 10, 10);
                g.endFill();
            }

            // Head
            g.beginFill(skin);
            g.drawCircle(cx, y + 20, 8.5);
            g.endFill();

            // Hair crown
            g.beginFill(hair);
            g.drawEllipse(cx - 9, y + 9, 18, 9);
            g.endFill();
        }
    }
}
