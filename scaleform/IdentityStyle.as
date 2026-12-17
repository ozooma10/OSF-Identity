package
{
    import flash.display.Graphics;
    import flash.display.MovieClip;
    import flash.text.TextField;
    import flash.text.TextFormat;

    public final class IdentityStyle
    {
        public static const MENU_TITLE_SIZE:Number = CONFIG::largeText ? 34 : 28;
        public static const TAB_SIZE:Number = CONFIG::largeText ? 22 : 18;
        public static const DETAIL_TITLE_SIZE:Number = CONFIG::largeText ? 34 : 28;
        public static const ROW_TITLE_SIZE:Number = CONFIG::largeText ? 23 : 20;
        public static const BODY_SIZE:Number = CONFIG::largeText ? 20 : 17;
        public static const SUB_SIZE:Number = CONFIG::largeText ? 17 : 15;
        public static const SECTION_SIZE:Number = CONFIG::largeText ? 17 : 14;
        public static const SMALL_SIZE:Number = CONFIG::largeText ? 16 : 13;

        // Authentic vanilla Starfield slate-teal & Constellation palette
        public static const SIDEBAR_BG:uint = 0x0A161D;
        public static const FOOTER_BG:uint = 0x071117;
        public static const PANEL_DARK:uint = 0x071016;
        public static const TBL_KEY_BG:uint = 0x16252E;
        public static const ROW_BG:uint = 0x182831;
        public static const ROW_HOVER:uint = 0x263B46;
        public static const ROW_DISABLED:uint = 0x111C23;

        // Vanilla Starfield inverted off-white selection bar
        public static const SEL_FILL:uint = 0xF1F2EC;
        public static const SEL_DISABLED_FILL:uint = 0xC6CDCE;
        public static const SEL_TEXT:uint = 0x08151C;
        public static const SEL_MUTED:uint = 0x3A4E59;

        public static const BORDER:uint = 0x31434D;
        public static const BORDER_LIGHT:uint = 0x526570;
        public static const SCROLL_TRACK:uint = 0x15232B;
        public static const SCROLL_THUMB:uint = 0xCDD5D8;

        public static const TEXT:uint = 0xF1F2EC;
        public static const MUTED:uint = 0x9DB2BE;
        public static const DIM:uint = 0x677D89;

        // Constellation instrument accents & semantic status tones
        public static const ORNAMENT_BLUE:uint = 0x719EB5;
        public static const ORNAMENT_RED:uint = 0xC65C45;
        public static const ORNAMENT_GOLD:uint = 0xD6B77D;

        public static const INFO:uint = 0x83B8D4;
        public static const WARN:uint = 0xE7B566;
        public static const WARN_ON_SEL:uint = 0x7A4B0C;
        public static const OK:uint = 0x7EC092;
        public static const OK_ON_SEL:uint = 0x1B5E36;
        public static const ERR:uint = 0xF07865;
        public static const ERR_ON_SEL:uint = 0x8F281A;
        public static const INFO_ON_SEL:uint = 0x1E516B;

        public static function field(
            text:String,
            x:Number,
            y:Number,
            width:Number,
            height:Number,
            size:Number,
            color:uint,
            multiline:Boolean = false,
            labelFont:Boolean = false):TextField
        {
            var result:TextField;
            if (CONFIG::previewMode) {
                result = new TextField();
                var previewFormat:TextFormat = new TextFormat("_sans", size, color, labelFont);
                result.defaultTextFormat = previewFormat;
            } else {
                var symbol:MovieClip = labelFont ? new IdentityLabelField() : new IdentityBodyField();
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

        public static function statusColor(kind:int, onSelected:Boolean = false):uint
        {
            if (onSelected) {
                switch (kind) {
                    case 1: return OK_ON_SEL;
                    case 2: return WARN_ON_SEL;
                    case 3: return ERR_ON_SEL;
                    case 5: return INFO_ON_SEL;
                    default: return SEL_MUTED;
                }
            }
            switch (kind) {
                case 1: return OK;
                case 2: return WARN;
                case 3: return ERR;
                case 5: return INFO;
                default: return MUTED;
            }
        }

        // Signature Constellation four-band accent bar along the header rule.
        public static function drawConstellationStripe(g:Graphics, x:Number, y:Number, width:Number):void
        {
            g.lineStyle(1, BORDER, 1);
            g.moveTo(x, y);
            g.lineTo(x + width, y);
            g.lineStyle();
            var bands:Array = [ORNAMENT_BLUE, TEXT, ORNAMENT_RED, ORNAMENT_GOLD];
            var segW:Number = 42;
            var segGap:Number = 3;
            for (var i:int = 0; i < bands.length; ++i) {
                g.beginFill(bands[i], 0.92);
                g.drawRect(x + i * (segW + segGap), y - 2, segW, 4);
                g.endFill();
            }
        }

        // Classic Starfield diamond indicator (filled for active/attention, hollow for neutral).
        public static function drawDiamond(g:Graphics, cx:Number, cy:Number, radius:Number, color:uint, filled:Boolean):void
        {
            if (filled) {
                g.lineStyle();
                g.beginFill(color, 1);
            } else {
                g.lineStyle(1.5, color, 0.9);
            }
            g.moveTo(cx, cy - radius);
            g.lineTo(cx + radius, cy);
            g.lineTo(cx, cy + radius);
            g.lineTo(cx - radius, cy);
            g.lineTo(cx, cy - radius);
            if (filled) {
                g.endFill();
            } else {
                g.lineStyle();
            }
        }

        // Subtle Starfield corner brackets framing the 3D stage aperture.
        public static function drawStageBrackets(g:Graphics, x:Number, y:Number, w:Number, h:Number):void
        {
            var arm:Number = 22;
            g.lineStyle(1.5, BORDER_LIGHT, 0.45);
            // Top-left
            g.moveTo(x + arm, y); g.lineTo(x, y); g.lineTo(x, y + arm);
            // Top-right
            g.moveTo(x + w - arm, y); g.lineTo(x + w, y); g.lineTo(x + w, y + arm);
            // Bottom-left
            g.moveTo(x, y + h - arm); g.lineTo(x, y + h); g.lineTo(x + arm, y + h);
            // Bottom-right
            g.moveTo(x + w - arm, y + h); g.lineTo(x + w, y + h); g.lineTo(x + w, y + h - arm);
            g.lineStyle();
        }
    }
}
