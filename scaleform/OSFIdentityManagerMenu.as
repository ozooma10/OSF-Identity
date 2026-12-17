package
{
    import flash.display.MovieClip;
    import flash.display.Stage;
    import flash.display.StageScaleMode;
    import flash.events.Event;
    import flash.events.KeyboardEvent;
    import flash.ui.Keyboard;

    [SWF(width="1920", height="1080", frameRate="60", backgroundColor="#0C0F13")]
    public final class OSFIdentityManagerMenu extends MovieClip
    {
        public var BGSCodeObj:Object = {};
        private var bridgeReady:Boolean = false;
        private var closing:Boolean = false;
        private var menuStage:Stage;
        private var panel:IdentityPanel;

        public function OSFIdentityManagerMenu()
        {
            if (stage) {
                initialize();
            } else {
                addEventListener(Event.ADDED_TO_STAGE, initialize);
            }
            addEventListener(Event.REMOVED_FROM_STAGE, removed);
        }

        public function onCodeObjCreate():void
        {
            bridgeReady = true;
            initialize();
        }

        private function initialize(event:Event = null):void
        {
            if (!stage || (!bridgeReady && !CONFIG::previewMode) || menuStage || closing) return;
            try {
                menuStage = stage;
                menuStage.scaleMode = StageScaleMode.SHOW_ALL;
                menuStage.stageFocusRect = false;
                panel = new IdentityPanel(BGSCodeObj, close);
                addChild(panel);
                menuStage.addEventListener(KeyboardEvent.KEY_DOWN, keyboard, true, 50);
                menuStage.addEventListener(KeyboardEvent.KEY_UP, keyboard, true, 50);
                addEventListener(Event.ENTER_FRAME, advance);
            } catch (error:Error) {
                fail(error);
            }
        }

        private function advance(event:Event):void
        {
            if (!closing && panel) {
                try {
                    panel.advance();
                } catch (error:Error) {
                    fail(error);
                }
            }
        }

        public function ProcessUserEvent(name:String, pressed:Boolean):Boolean
        {
            return panel && !closing && panel.userEvent(name, pressed);
        }

        private function keyboard(event:KeyboardEvent):void
        {
            if (!panel || closing) return;
            var down:Boolean = (event.type == KeyboardEvent.KEY_DOWN);

            if (panel.isSearchActive()) {
                event.stopImmediatePropagation();
                event.preventDefault();
                if (down) {
                    panel.handleSearchKey(event.keyCode, event.charCode);
                }
                return;
            }

            if (down && (event.charCode == 47 || event.keyCode == 191)) {
                event.stopImmediatePropagation();
                event.preventDefault();
                panel.setSearchActive(true);
                return;
            }

            var name:String;
            switch (event.keyCode) {
                case Keyboard.UP:
                case 87: // W
                    name = "Up"; break;
                case Keyboard.DOWN:
                case 83: // S
                    name = "Down"; break;
                case Keyboard.LEFT:
                case 65: // A
                    name = "Left"; break;
                case Keyboard.RIGHT:
                case 68: // D
                    name = "Right"; break;
                case Keyboard.PAGE_UP: name = "PageUp"; break;
                case Keyboard.PAGE_DOWN: name = "PageDown"; break;
                case Keyboard.ENTER:
                case Keyboard.SPACE:
                    name = "Accept"; break;
                case Keyboard.ESCAPE:
                case Keyboard.TAB:
                    name = "Cancel"; break;
                case 81: // Q
                case 219: // [
                    name = "LShoulder"; break;
                case 69: // E
                case 221: // ]
                    name = "RShoulder"; break;
                case 84: // T toggles Technical details in detail view
                    name = "YButton"; break;
                default:
                    return;
            }
            event.stopImmediatePropagation();
            event.preventDefault();
            ProcessUserEvent(name, down);
        }

        private function fail(error:Error):void
        {
            closing = true;
            if (BGSCodeObj && BGSCodeObj.close) {
                var stack:String = error.getStackTrace();
                BGSCodeObj.close(stack ? stack : error.toString());
            }
        }

        private function close():void
        {
            if (closing) return;
            closing = true;
            if (BGSCodeObj && BGSCodeObj.close) {
                BGSCodeObj.close();
            }
        }

        private function removed(event:Event):void
        {
            if (event.target != this || !menuStage) return;
            removeEventListener(Event.ENTER_FRAME, advance);
            menuStage.removeEventListener(KeyboardEvent.KEY_DOWN, keyboard, true);
            menuStage.removeEventListener(KeyboardEvent.KEY_UP, keyboard, true);
            if (panel) panel.dispose();
            menuStage = null;
        }
    }
}
