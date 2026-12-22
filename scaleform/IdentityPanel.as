package
{
    import flash.display.Graphics;
    import flash.display.Sprite;
    import flash.display.Stage;
    import flash.events.Event;
    import flash.events.MouseEvent;
    import flash.geom.Point;
    import flash.text.TextField;

    public final class IdentityPanel extends Sprite
    {
        // NpcPreviewStage frames the portrait from x=728 rightward; the panel ends there.
        private static const PANEL_W:int = 728;
        private static const RAIL_X:int = 44;
        private static const RAIL_W:int = 38;
        private static const SCROLL_X:int = 108;
        private static const LEFT:int = 124;
        private static const WIDTH:int = 576;
        private static const TOP:int = 44;
        private static const RIGHT_EDGE:int = 1872;

        private static const TAB_RULE_Y:int = 90;
        private static const HEADING_Y:int = 104;
        private static const LIST_TOP:int = 144;
        // Keep in step with ManagerViewModel::kVisibleListRows and kVisibleDetailChoices.
        private static const VISIBLE_ROWS:int = 17;
        private static const VISIBLE_CHOICES:int = 9;
        private static const ROW_H:int = 44;
        private static const ROW_PITCH:int = 46;
        private static const HELP_Y:int = 936;
        private static const FOOTER_Y:int = 1004;

        // Columns inside a row, separated by a 3px gap like the inventory's value cell.
        private static const GAP:int = 3;
        private static const NAME_W:int = 290;
        private static const INDEX_W:int = 48;
        private static const CHECK_W:int = 48;
        private static const PAD:int = 16;

        private static const TECH_NAV_H:int = 36;
        private static const TECH_VALUE_X:int = 176;

        private var code:Object;
        private var onClose:Function;
        private var state:Object;
        private var gamepad:Boolean = false;
        private var firstPoll:Boolean = true;

        private var dragging:Boolean = false;
        private var dragStage:Stage;
        private var lastDrag:Point;

        private var viewport:Sprite;
        private var panel:Sprite;

        private var tabs:Array = [];
        private var tabRule:Sprite;
        private var tabKeys:Array = [];

        private var headingLine:Sprite;
        private var headingLeft:TextField;
        private var headingRight:TextField;
        private var headingButton:Sprite;

        private var listView:Sprite;
        private var listSlots:Array = [];
        private var emptyTitle:TextField;
        private var emptyText:TextField;

        private var detailView:Sprite;
        private var detailTitle:TextField;
        private var detailNote:TextField;
        private var choicesHeading:TextField;
        private var choicesLine:Sprite;
        private var choiceSlots:Array = [];
        private var techPanel:Sprite;
        private var techRows:Array = [];
        private var techFirst:int = 0;
        private var techNext:int = 0;
        private var techSignature:String = "";
        private var techNav:Sprite;
        private var techCaption:TextField;

        private var scrollBar:Sprite;
        private var helpText:TextField;
        private var helpLine:Sprite;

        private var footer:Sprite;
        private var footerNote:TextField;
        private var prompts:Array = [];

        private var stageOverlay:Sprite;
        private var stageStatus:TextField;
        private var stageStatusBack:Sprite;
        private var card:Sprite;
        private var cardTitle:TextField;
        private var cardText:TextField;

        public function IdentityPanel(nativeCode:Object, closeFn:Function)
        {
            code = nativeCode;
            onClose = closeFn;
            buildViewport();
            buildPanel();
            buildTabs();
            buildHeading();
            buildList();
            buildDetail();
            buildHelp();
            buildStageOverlay();
            buildFooter();
        }

        public function advance():void
        {
            if (!code || !code.pollState) return;
            var res:Object = code.pollState(firstPoll);
            if (!res) return;
            if (res.changed) firstPoll = false;
            var pad:Boolean = Boolean(res.gamepad);
            if (pad != gamepad) {
                gamepad = pad;
                paintTabs();
                paintFooter();
            }
            if (res.changed) {
                state = res;
                render();
            }
        }

        public function userEvent(name:String, pressed:Boolean):Boolean
        {
            if (name != "Up" && name != "Down" && name != "Left" && name != "Right" &&
                name != "Accept" && name != "Cancel" && name != "LShoulder" && name != "RShoulder" &&
                name != "YButton" && name != "PageUp" && name != "PageDown") {
                return false;
            }

            if (!pressed) {
                if (name == "Cancel") backOrClose();
                return true;
            }

            switch (name) {
                case "Up": dispatch("move", "-1"); break;
                case "Down": dispatch("move", "1"); break;
                case "PageUp": dispatch("move", "-5"); break;
                case "PageDown": dispatch("move", "5"); break;
                case "Left":
                    if (inDetail) dispatch("back");
                    else dispatch("tab", "0");
                    break;
                case "Right":
                    if (state && !inDetail) dispatch("activate");
                    else if (techPanel.visible && techNav.visible) nextTechnicalPage();
                    break;
                case "LShoulder":
                case "RShoulder":
                    dispatch("toggleTab");
                    break;
                case "YButton":
                    if (inDetail) dispatch("toggleTechnical");
                    break;
                case "Accept":
                    dispatch("activate");
                    break;
            }
            return true;
        }

        public function dispose():void
        {
            endDrag();
        }

        private function get inDetail():Boolean { return state && int(state.mode) == 1; }
        private function get inPacks():Boolean { return state && int(state.tab) == 1; }
        private function get filterName():String
        {
            return state && !inDetail && !inPacks && state.packFilterFriendly ? String(state.packFilterFriendly) : "";
        }

        // Native "back" leaves a detail page, then a pack filter. Only then does the menu close.
        private function backOrClose():void
        {
            if (dispatch("back")) return;
            endDrag();
            if (onClose != null) onClose();
        }

        private function dispatch(cmd:String, arg:String = ""):Boolean
        {
            return code && code.command ? Boolean(code.command(cmd, arg)) : false;
        }

        // ---- Construction ----

        private function buildViewport():void
        {
            viewport = new Sprite();
            viewport.x = PANEL_W;
            var g:Graphics = viewport.graphics;
            if (CONFIG::previewMode) {
                // Stand-in for the live portrait, offline only.
                IdentityStyle.rect(g, 0, 0, 1920 - PANEL_W, 1080, 0x16242C);
                IdentityStyle.rect(g, 0, 860, 1920 - PANEL_W, 220, 0x111D24);
                for each (var part:Array in [[556, 215, 48, 60, 16], [470, 250, 220, 330, 90], [428, 268, 62, 330, 60],
                        [670, 268, 62, 330, 60], [484, 520, 90, 440, 50], [586, 520, 90, 440, 50]]) {
                    g.beginFill(0x2E3F48);
                    g.drawRoundRect(part[0], part[1], part[2], part[3], part[4], part[4]);
                    g.endFill();
                }
                g.beginFill(0x2E3F48);
                g.drawEllipse(530, 110, 100, 126);
                g.endFill();
            } else {
                IdentityStyle.rect(g, 0, 0, 1920 - PANEL_W + 4096, FOOTER_Y, 0x000000, 0.001);
            }
            viewport.addEventListener(MouseEvent.MOUSE_DOWN, onViewportMouseDown);
            viewport.addEventListener(MouseEvent.MOUSE_WHEEL, onViewportWheel);
            addChild(viewport);
        }

        private function buildPanel():void
        {
            panel = new Sprite();
            panel.addEventListener(MouseEvent.MOUSE_WHEEL, onPanelWheel);
            addChild(panel);
            var g:Graphics = panel.graphics;
            // The oversized bleed covers ultrawide margins.
            IdentityStyle.rect(g, -4096, -4096, PANEL_W + 4096, 9272, IdentityStyle.PANEL, 0.94);

            var title:TextField = IdentityStyle.field("IDENTITY", 0, 0, 400, 56, IdentityStyle.TITLE_SIZE, IdentityStyle.TEXT, IdentityStyle.LIGHT);
            var titleLength:Number = Math.ceil(title.textWidth) + 8;
            var titleHeight:Number = title.textHeight;
            title.width = titleLength;
            title.rotation = -90;
            title.x = RAIL_X + Math.round((RAIL_W - titleHeight) / 2) - 2;
            title.y = TOP + titleLength;
            panel.addChild(title);
            IdentityStyle.hazardRail(g, RAIL_X, TOP + titleLength + 24, LIST_TOP + VISIBLE_ROWS * ROW_PITCH - 2, RAIL_W);

            scrollBar = new Sprite();
            scrollBar.x = SCROLL_X;
            panel.addChild(scrollBar);
        }

        private function button(parent:Sprite, handler:Function):Sprite
        {
            var result:Sprite = new Sprite();
            result.buttonMode = true;
            result.mouseChildren = false;
            result.addEventListener(MouseEvent.CLICK, handler);
            parent.addChild(result);
            return result;
        }

        private function hitRect(target:Sprite, w:Number, h:Number):void
        {
            target.graphics.clear();
            IdentityStyle.rect(target.graphics, 0, 0, w, h, 0x000000, 0.001);
        }

        private function buildTabs():void
        {
            tabRule = new Sprite();
            panel.addChild(tabRule);
            var names:Array = ["PEOPLE", "PACKS"];
            for (var i:int = 0; i < names.length; ++i) {
                var tab:Sprite = button(panel, onTabClick);
                tab.name = String(i);
                tab.y = TOP - 6;
                var label:TextField = IdentityStyle.field(names[i], 0, 0, 240, 46, IdentityStyle.TAB_SIZE, IdentityStyle.TEXT, IdentityStyle.LIGHT);
                tab.addChild(label);
                label.width = Math.ceil(label.textWidth) + 8;
                IdentityStyle.centerLabel(label, 46);
                hitRect(tab, label.width, 50);
                tabs.push({ clip: tab, label: label });
            }
            for (var k:int = 0; k < 2; ++k) {
                var holder:Sprite = button(panel, onToggleTabClick);
                holder.y = TOP + 1;
                tabKeys.push({ clip: holder, key: makeKey(holder) });
            }
            paintTabs();
        }

        private function buildHeading():void
        {
            headingLine = new Sprite();
            panel.addChild(headingLine);
            headingLeft = IdentityStyle.field("", LEFT, HEADING_Y, WIDTH, 34, IdentityStyle.HEADING_SIZE, IdentityStyle.TEXT, IdentityStyle.LIGHT);
            headingRight = IdentityStyle.field("", LEFT, HEADING_Y, WIDTH, 34, IdentityStyle.HEADING_SIZE, IdentityStyle.TEXT, IdentityStyle.LIGHT);
            panel.addChild(headingLeft);
            panel.addChild(headingRight);
            // Returns from a detail page, or clears the pack filter.
            headingButton = button(panel, onHeadingClick);
            headingButton.x = LEFT;
            headingButton.y = HEADING_Y - 4;
            hitRect(headingButton, WIDTH, 36);
        }

        private function buildList():void
        {
            listView = new Sprite();
            panel.addChild(listView);
            for (var i:int = 0; i < VISIBLE_ROWS; ++i) {
                var slot:Sprite = button(listView, onListRowClick);
                slot.x = LEFT;
                slot.y = LIST_TOP + i * ROW_PITCH;
                slot.name = String(i);
                slot.addEventListener(MouseEvent.ROLL_OVER, onListRowOver);
                var header:TextField = IdentityStyle.field("", 0, 0, WIDTH, 28, IdentityStyle.CAPTION_SIZE, IdentityStyle.MUTED, IdentityStyle.LABEL);
                var index:TextField = IdentityStyle.field("", 0, 0, INDEX_W, 32, IdentityStyle.CAPTION_SIZE, IdentityStyle.MUTED, IdentityStyle.LABEL);
                IdentityStyle.align(index, "center");
                var title:TextField = IdentityStyle.field("", PAD, 0, 100, 34, IdentityStyle.ROW_SIZE, IdentityStyle.TEXT);
                var value:TextField = IdentityStyle.field("", 0, 0, 100, 30, IdentityStyle.VALUE_SIZE, IdentityStyle.MUTED);
                var tag:TextField = IdentityStyle.field("", 0, 0, 100, 28, IdentityStyle.TAG_SIZE, IdentityStyle.MUTED, IdentityStyle.LABEL);
                slot.addChild(header);
                slot.addChild(index);
                slot.addChild(title);
                slot.addChild(value);
                slot.addChild(tag);
                slot.visible = false;
                listSlots.push({ clip: slot, header: header, index: index, title: title, value: value, tag: tag, itemIndex: -1 });
            }
            emptyTitle = IdentityStyle.field("", LEFT, LIST_TOP + 12, WIDTH, 34, IdentityStyle.ROW_SIZE, IdentityStyle.TEXT);
            emptyText = IdentityStyle.field("", LEFT, LIST_TOP + 46, WIDTH, 90, IdentityStyle.VALUE_SIZE, IdentityStyle.MUTED, IdentityStyle.BODY, true);
            listView.addChild(emptyTitle);
            listView.addChild(emptyText);
        }

        private function buildDetail():void
        {
            detailView = new Sprite();
            panel.addChild(detailView);
            detailTitle = IdentityStyle.field("", LEFT, 150, WIDTH, 54, IdentityStyle.TITLE_SIZE, IdentityStyle.TEXT, IdentityStyle.LIGHT);
            detailNote = IdentityStyle.field("", LEFT, CONFIG::largeText ? 204 : 200, WIDTH, 60, IdentityStyle.VALUE_SIZE, IdentityStyle.MUTED, IdentityStyle.BODY, true);
            choicesHeading = IdentityStyle.field("", LEFT, 0, WIDTH, 34, IdentityStyle.HEADING_SIZE, IdentityStyle.TEXT, IdentityStyle.LIGHT);
            choicesLine = new Sprite();
            choicesLine.x = LEFT;
            IdentityStyle.rect(choicesLine.graphics, 0, 0, WIDTH, 2, IdentityStyle.LINE);
            detailView.addChild(detailTitle);
            detailView.addChild(detailNote);
            detailView.addChild(choicesHeading);
            detailView.addChild(choicesLine);

            for (var i:int = 0; i < VISIBLE_CHOICES; ++i) {
                var row:Sprite = button(detailView, onChoiceClick);
                row.x = LEFT;
                row.name = String(i);
                row.addEventListener(MouseEvent.ROLL_OVER, onChoiceOver);
                var label:TextField = IdentityStyle.field("", 0, 0, 100, 34, IdentityStyle.ROW_SIZE, IdentityStyle.TEXT);
                var tag:TextField = IdentityStyle.field("", 0, 0, 100, 28, IdentityStyle.CAPTION_SIZE, IdentityStyle.MUTED, IdentityStyle.LABEL);
                row.addChild(label);
                row.addChild(tag);
                choiceSlots.push({ clip: row, label: label, tag: tag, index: -1 });
            }

            techPanel = new Sprite();
            techPanel.x = LEFT;
            techPanel.visible = false;
            detailView.addChild(techPanel);
            techNav = button(techPanel, nextTechnicalPage);
            IdentityStyle.rect(techNav.graphics, 0, 0, WIDTH, TECH_NAV_H, IdentityStyle.ROW, IdentityStyle.ROW_ALPHA);
            techCaption = IdentityStyle.field("", PAD, 0, WIDTH - 2 * PAD, TECH_NAV_H, IdentityStyle.CAPTION_SIZE, IdentityStyle.TEXT, IdentityStyle.LABEL);
            techNav.addChild(techCaption);
        }

        // One description line for whatever is highlighted, like the native Settings menu.
        private function buildHelp():void
        {
            helpLine = new Sprite();
            helpLine.x = LEFT;
            helpLine.y = HELP_Y;
            IdentityStyle.rect(helpLine.graphics, 0, 0, WIDTH, 1, IdentityStyle.LINE_DIM);
            panel.addChild(helpLine);
            helpText = IdentityStyle.field("", LEFT, HELP_Y + 8, WIDTH, 58, IdentityStyle.VALUE_SIZE, IdentityStyle.TEXT, IdentityStyle.BODY, true);
            panel.addChild(helpText);
        }

        private function buildStageOverlay():void
        {
            stageOverlay = new Sprite();
            stageOverlay.mouseEnabled = false;
            stageOverlay.mouseChildren = false;
            addChild(stageOverlay);

            stageStatusBack = new Sprite();
            stageOverlay.addChild(stageStatusBack);
            stageStatus = IdentityStyle.field("", PANEL_W, 500, 1920 - PANEL_W, 34, IdentityStyle.CAPTION_SIZE, IdentityStyle.TEXT, IdentityStyle.LABEL);
            IdentityStyle.align(stageStatus, "center");
            stageOverlay.addChild(stageStatus);

            card = new Sprite();
            card.y = TOP;
            stageOverlay.addChild(card);
            cardTitle = IdentityStyle.field("", 20, 8, 460, 44, IdentityStyle.TAB_SIZE, IdentityStyle.TEXT, IdentityStyle.LIGHT);
            cardText = IdentityStyle.field("", 20, 0, 460, 30, IdentityStyle.VALUE_SIZE, IdentityStyle.MUTED);
            card.addChild(cardTitle);
            card.addChild(cardText);
        }

        private function buildFooter():void
        {
            footer = new Sprite();
            footer.y = FOOTER_Y;
            addChild(footer);
            IdentityStyle.rect(footer.graphics, -4096, 0, 1920 + 8192, 76 + 4096, IdentityStyle.FOOTER, 0.82);

            footerNote = IdentityStyle.field("", LEFT, 0, WIDTH, 30, IdentityStyle.CAPTION_SIZE, IdentityStyle.INFO, IdentityStyle.LABEL);
            IdentityStyle.setText(footerNote, "0");
            IdentityStyle.centerLabel(footerNote, 76);
            footer.addChild(footerNote);

            // Laid out right to left, so Close always sits in the corner.
            var handlers:Array = [onCloseClick, onAcceptClick, onTechnicalClick, null, null];
            for (var i:int = 0; i < handlers.length; ++i) {
                var holder:Sprite = new Sprite();
                holder.y = 22;
                holder.mouseChildren = false;
                if (handlers[i] != null) {
                    holder.buttonMode = true;
                    holder.addEventListener(MouseEvent.CLICK, handlers[i]);
                }
                footer.addChild(holder);
                var label:TextField = IdentityStyle.field("", 0, 0, 300, 32, IdentityStyle.CAPTION_SIZE, IdentityStyle.TEXT, IdentityStyle.LABEL);
                holder.addChild(label);
                prompts.push({ clip: holder, label: label, key: makeKey(holder) });
            }
            paintFooter();
        }

        // ---- Key hints ----

        private function makeKey(parent:Sprite):Object
        {
            var clip:Sprite = new Sprite();
            parent.addChild(clip);
            var text:TextField = IdentityStyle.field("", 0, 0, 120, 32, IdentityStyle.TAG_SIZE, IdentityStyle.TEXT, IdentityStyle.LABEL);
            IdentityStyle.align(text, "center");
            var glyph:TextField = IdentityStyle.field("", 0, 0, 60, 44, IdentityStyle.GLYPH_SIZE, IdentityStyle.TEXT, IdentityStyle.GLYPH);
            clip.addChild(text);
            clip.addChild(glyph);
            return { clip: clip, text: text, glyph: glyph };
        }

        // The player's current binding, read by native code. Empty when unbound.
        private function boundKey(member:String):String
        {
            return state && state[member] ? String(state[member]).toUpperCase() : "";
        }

        // Keyboard keys get the native outlined cap. Controller buttons are characters in
        // the game's button font, using the letters from its NameToTextMap.
        private function paintKey(key:Object, keyName:String, glyphChar:String):Number
        {
            var g:Graphics = key.clip.graphics;
            g.clear();
            key.text.visible = !gamepad;
            key.glyph.visible = gamepad;
            if (gamepad) {
                IdentityStyle.setText(key.glyph, glyphChar);
                IdentityStyle.centerLabel(key.glyph, 32);
                return Math.ceil(key.glyph.textWidth) + 4;
            }
            IdentityStyle.setText(key.text, keyName);
            if (!keyName.length) return 0;
            var w:Number = Math.max(34, Math.ceil(key.text.textWidth) + 22);
            key.text.width = w;
            IdentityStyle.centerLabel(key.text, 32);
            g.lineStyle(1, IdentityStyle.TEXT, 0.9);
            g.drawRoundRect(0, 0, w, 32, 14, 14);
            g.lineStyle();
            return w;
        }

        private function paintTabs():void
        {
            var active:int = state ? int(state.tab) : 0;
            var x:Number = LEFT;
            tabKeys[0].clip.x = x;
            var keyW:Number = paintKey(tabKeys[0].key, boundKey("previousTabKey"), "G");
            hitRect(tabKeys[0].clip, keyW, 32);
            x += keyW + 22;
            var g:Graphics = tabRule.graphics;
            g.clear();
            IdentityStyle.rect(g, LEFT, TAB_RULE_Y, WIDTH, 1, IdentityStyle.LINE_DIM);
            for (var i:int = 0; i < tabs.length; ++i) {
                tabs[i].clip.x = x;
                IdentityStyle.setColor(tabs[i].label, i == active ? IdentityStyle.TEXT : IdentityStyle.DIM);
                if (i == active) IdentityStyle.rect(g, x + 2, TAB_RULE_Y - 3, tabs[i].label.width - 4, 4, IdentityStyle.TEXT);
                x += tabs[i].label.width + 28;
            }
            tabKeys[1].clip.x = x - 6;
            hitRect(tabKeys[1].clip, paintKey(tabKeys[1].key, boundKey("nextTabKey"), "L"), 32);
        }

        private function placePrompt(slot:int, right:Number, text:String, keyName:String, glyphChar:String):Number
        {
            var prompt:Object = prompts[slot];
            prompt.clip.visible = text.length > 0;
            if (!prompt.clip.visible) return right;
            IdentityStyle.setText(prompt.label, text);
            prompt.label.width = Math.ceil(prompt.label.textWidth) + 6;
            IdentityStyle.centerLabel(prompt.label, 32);
            prompt.key.clip.x = prompt.label.width + 8;
            var w:Number = prompt.key.clip.x + paintKey(prompt.key, keyName, glyphChar);
            hitRect(prompt.clip, w, 32);
            prompt.clip.x = right - w;
            return right - w - 30;
        }

        private function paintFooter():void
        {
            var hasItems:Boolean = inDetail || (state && int(state.selectableCount) > 0);
            var right:Number = RIGHT_EDGE;
            right = placePrompt(0, right, inDetail ? "BACK" : (filterName.length ? "SHOW ALL" : "CLOSE"), "ESC", "B");
            right = placePrompt(1, right, hasItems ? (inDetail ? "SELECT" : "OPEN") : "", "ENTER", "A");
            right = placePrompt(2, right, inDetail ? "DETAILS" : "", boundKey("detailsKey"), "D");
            right = placePrompt(3, right, gamepad ? "" : "ZOOM", "SCROLL", "");
            placePrompt(4, right, "ROTATE", "DRAG", "K");

            var pending:int = state ? int(state.pendingChanges) : 0;
            IdentityStyle.setText(footerNote, pending == 0 ? "" :
                pending + (pending == 1 ? " CHANGE APPLIES" : " CHANGES APPLY") + " WHEN YOU CLOSE");
        }

        // ---- Rendering ----

        private function render():void
        {
            if (!state) return;
            paintTabs();
            paintFooter();
            listView.visible = !inDetail;
            detailView.visible = inDetail;
            if (!inDetail || !state.showTechnical) {
                techFirst = 0;
                techSignature = "";
            }
            if (inDetail) renderDetail();
            else renderList();
            renderStage();
        }

        // Column captions over the list. With a right-hand action the whole line is clickable.
        private function renderHeading(left:String, right:String, rightX:Number, action:Boolean):void
        {
            headingLine.graphics.clear();
            if (!inDetail) IdentityStyle.rect(headingLine.graphics, LEFT, LIST_TOP - 8, WIDTH, 2, IdentityStyle.LINE);
            headingButton.visible = action;
            headingRight.visible = right.length > 0;
            if (right.length) {
                IdentityStyle.setColor(headingRight, action ? IdentityStyle.INFO : IdentityStyle.TEXT);
                IdentityStyle.setText(headingRight, right);
                headingRight.width = Math.ceil(headingRight.textWidth) + 8;
                headingRight.x = action ? LEFT + WIDTH - headingRight.width : rightX;
            }
            headingLeft.width = right.length ? headingRight.x - LEFT - 12 : WIDTH;
            IdentityStyle.setColor(headingLeft, inDetail ? IdentityStyle.MUTED : IdentityStyle.TEXT);
            IdentityStyle.fit(headingLeft, left);
        }

        private function renderList():void
        {
            var packs:Boolean = inPacks;
            var rows:Array = state.rows as Array;
            var hasRows:Boolean = rows && rows.length > 0;
            var nameX:int = packs ? INDEX_W + GAP : 0;
            var nameW:int = packs ? NAME_W - (CONFIG::largeText ? 34 : 14) : NAME_W;
            var valueX:int = nameX + nameW + GAP;

            if (filterName.length) renderHeading(filterName.toUpperCase(), "SHOW ALL", 0, true);
            else renderHeading(packs ? "PRIORITY" : "PERSON", packs ? "CHANGES" : "LOOK", LEFT + valueX + PAD - 2, false);

            emptyTitle.visible = emptyText.visible = !hasRows;
            if (!hasRows) {
                IdentityStyle.setText(emptyTitle, String(state.emptyTitle || ""));
                IdentityStyle.setText(emptyText, String(state.emptySubtitle || ""));
            }

            for (var i:int = 0; i < VISIBLE_ROWS; ++i) {
                var slot:Object = listSlots[i];
                var data:Object = hasRows && i < rows.length ? rows[i] : null;
                slot.clip.visible = data != null;
                slot.itemIndex = -1;
                if (!data) continue;

                var g:Graphics = slot.clip.graphics;
                g.clear();
                var isHeader:Boolean = Boolean(data.isHeader);
                slot.clip.buttonMode = !isHeader;
                slot.header.visible = isHeader;
                slot.index.visible = !isHeader && packs;
                slot.title.visible = slot.value.visible = slot.tag.visible = !isHeader;
                if (isHeader) {
                    IdentityStyle.setText(slot.header, String(data.title || "").toUpperCase());
                    slot.header.y = ROW_H - Math.round(slot.header.textHeight) - 8;
                    continue;
                }

                slot.itemIndex = int(data.itemIndex);
                var selected:Boolean = Boolean(data.selected);
                var attention:Boolean = Boolean(data.needsAttention);
                var off:Boolean = packs && !data.active;
                if (packs) IdentityStyle.cell(g, 0, 0, INDEX_W, ROW_H, selected);
                IdentityStyle.cell(g, nameX, 0, nameW, ROW_H, selected);
                IdentityStyle.cell(g, valueX, 0, WIDTH - valueX, ROW_H, selected);
                if (attention) IdentityStyle.corner(g, 0, 0, 14, selected ? IdentityStyle.WARN_ON_SEL : IdentityStyle.WARN);

                var tagText:String = String(data.rightTag || "").toUpperCase();
                if (packs) {
                    IdentityStyle.setColor(slot.index, selected ? IdentityStyle.SEL_MUTED : IdentityStyle.MUTED);
                    IdentityStyle.setText(slot.index, off ? "-" : tagText.replace("#", ""));
                    IdentityStyle.centerLabel(slot.index, ROW_H);
                    tagText = "";
                }

                IdentityStyle.setColor(slot.tag, selected ? IdentityStyle.SEL_MUTED : IdentityStyle.DIM);
                IdentityStyle.setText(slot.tag, tagText);
                slot.tag.width = Math.ceil(slot.tag.textWidth) + 6;
                slot.tag.x = WIDTH - 12 - slot.tag.width;
                IdentityStyle.centerLabel(slot.tag, ROW_H);

                slot.title.x = nameX + PAD - 2;
                slot.title.width = nameW - PAD - 4;
                IdentityStyle.setColor(slot.title, selected ? IdentityStyle.SEL_TEXT : (off ? IdentityStyle.DIM : IdentityStyle.TEXT));
                IdentityStyle.fit(slot.title, String(data.title || ""));
                IdentityStyle.centerLabel(slot.title, ROW_H);

                slot.value.x = valueX + PAD - 2;
                slot.value.width = (tagText.length ? slot.tag.x - 8 : WIDTH - 8) - slot.value.x;
                // People wearing a pack read brighter than those left alone.
                IdentityStyle.setColor(slot.value, !selected && !attention && !data.active
                    ? IdentityStyle.DIM : IdentityStyle.statusColor(int(data.subtitleKind), selected));
                IdentityStyle.fit(slot.value, String(data.subtitle || ""));
                IdentityStyle.centerLabel(slot.value, ROW_H);
            }

            paintScroll(LIST_TOP, VISIBLE_ROWS * ROW_PITCH - 2, int(state.flatOffset), VISIBLE_ROWS, int(state.flatTotal));
            renderHelp(String(state.attentionBanner || ""), IdentityStyle.WARN);
        }

        private function renderDetail():void
        {
            renderHeading("< " + String(state.backLabel || "Back").toUpperCase(), "", 0, true);
            IdentityStyle.fit(detailTitle, String(state.detailTitle || "").toUpperCase());

            // A problem replaces a person's status. A pack keeps its priority line, the only sign that a move worked.
            var problem:String = String(state.attentionBanner || "");
            var note:String = String(state.detailSubtitle || "");
            if (problem.length) note = inPacks ? note + "\n" + problem : problem;
            IdentityStyle.setColor(detailNote, problem.length ? IdentityStyle.WARN : IdentityStyle.MUTED);
            IdentityStyle.fit(detailNote, note, IdentityStyle.VALUE_SIZE * 2.7);
            var y:Number = Math.round(detailNote.y + detailNote.textHeight) + 26;

            IdentityStyle.setText(choicesHeading, String(state.choicesHeading || "").toUpperCase());
            choicesHeading.y = y;
            choicesLine.y = y + 32;
            y += 40;

            var choices:Array = state.choices as Array;
            var count:int = choices ? choices.length : 0;
            choicesHeading.visible = choicesLine.visible = count > 0;
            var choicesTop:Number = y;
            var help:String = "";
            for (var i:int = 0; i < VISIBLE_CHOICES; ++i) {
                var slot:Object = choiceSlots[i];
                slot.clip.visible = i < count;
                slot.index = -1;
                if (i >= count) continue;
                var choice:Object = choices[i];
                slot.index = int(choice.index);
                if (choice.isTechnical && i > 0) y += 14;
                slot.clip.y = y;
                y += ROW_PITCH;
                if (choice.selected) help = String(choice.sublabel || "");
                paintChoice(slot, choice, !inPacks && !choice.isTechnical);
            }
            paintScroll(choicesTop, y - choicesTop - 2, count > 0 ? int(choices[0].index) : 0, count, int(state.choiceTotal));

            renderTechnical(y + 12);
            renderHelp(help == problem ? "" : help, IdentityStyle.MUTED);
        }

        private function paintChoice(slot:Object, choice:Object, checkable:Boolean):void
        {
            var g:Graphics = slot.clip.graphics;
            g.clear();
            var selected:Boolean = Boolean(choice.selected);
            var enabled:Boolean = Boolean(choice.enabled);
            var labelX:int = checkable ? CHECK_W + GAP : 0;
            if (checkable) {
                IdentityStyle.cell(g, 0, 0, CHECK_W, ROW_H, selected, !enabled);
                if (choice.active) IdentityStyle.check(g, CHECK_W / 2, ROW_H / 2, selected ? IdentityStyle.SEL_TEXT : IdentityStyle.TEXT);
                else if (int(choice.kind) == 2) IdentityStyle.corner(g, 0, 0, 14, selected ? IdentityStyle.WARN_ON_SEL : IdentityStyle.WARN);
            }
            IdentityStyle.cell(g, labelX, 0, WIDTH - labelX, ROW_H, selected, !enabled);

            IdentityStyle.setColor(slot.tag, IdentityStyle.statusColor(int(choice.kind), selected));
            IdentityStyle.setText(slot.tag, String(choice.rightTag || "").toUpperCase());
            slot.tag.width = Math.ceil(slot.tag.textWidth) + 6;
            slot.tag.x = WIDTH - 14 - slot.tag.width;
            IdentityStyle.centerLabel(slot.tag, ROW_H);

            slot.label.x = labelX + PAD - 2;
            slot.label.width = slot.tag.x - 12 - slot.label.x;
            IdentityStyle.setColor(slot.label, selected
                ? (enabled ? IdentityStyle.SEL_TEXT : IdentityStyle.SEL_MUTED)
                : (enabled ? IdentityStyle.TEXT : IdentityStyle.DIM));
            IdentityStyle.fit(slot.label, String(choice.label || ""));
            IdentityStyle.centerLabel(slot.label, ROW_H);
        }

        private function nextTechnicalPage(event:MouseEvent = null):void
        {
            techFirst = techNext;
            renderTechnical(techPanel.y);
        }

        private function renderTechnical(top:Number):void
        {
            var rows:Array = state.technicalRows as Array;
            techPanel.visible = Boolean(state.showTechnical) && rows && rows.length > 0;
            if (!techPanel.visible) return;
            techPanel.y = top;
            techPanel.graphics.clear();

            var sig:String = String(state.tab) + "|" + String(state.detailTitle || "") + "|" + rows.length;
            for (var s:int = 0; s < rows.length; ++s) {
                sig += "\n" + String(rows[s].label || "") + "=" + String(rows[s].value || "");
            }
            if (sig != techSignature) {
                techSignature = sig;
                techFirst = 0;
            }
            if (techFirst >= rows.length) techFirst = 0;

            // Page at row boundaries using the actual wrapped height in the current font.
            // Only reserve space for the page bar when all rows do not fit on one page.
            var fullHeight:Number = Math.max(40, HELP_Y - top - 8);
            var pagedHeight:Number = Math.max(40, HELP_Y - top - TECH_NAV_H - 8);
            var limit:Number = techFirst == 0 ? fullHeight : pagedHeight;
            var y:Number = 0;
            var count:int = 0;
            var bottoms:Array = [];
            for (var i:int = techFirst; i < rows.length; ++i) {
                if (count == techRows.length) {
                    var key:TextField = IdentityStyle.field("", 0, 0, TECH_VALUE_X - 8, 28, IdentityStyle.TAG_SIZE, IdentityStyle.MUTED, IdentityStyle.LABEL);
                    var text:TextField = IdentityStyle.field("", TECH_VALUE_X, 0, WIDTH - TECH_VALUE_X, fullHeight, IdentityStyle.CAPTION_SIZE, IdentityStyle.TEXT, IdentityStyle.BODY, true);
                    techPanel.addChild(key);
                    techPanel.addChild(text);
                    techRows.push({ key: key, text: text });
                }
                var row:Object = techRows[count];
                IdentityStyle.fit(row.text, String(rows[i].value || ""), Math.max(24, limit - 12));
                var h:Number = Math.max(32, Math.ceil(row.text.textHeight) + 12);
                if (count > 0 && y + h > limit) break;
                IdentityStyle.fit(row.key, String(rows[i].label || "").toUpperCase());
                row.key.visible = row.text.visible = true;
                row.text.y = y + 4;
                row.text.height = h - 4;
                row.key.y = y + 4 + Math.round((IdentityStyle.CAPTION_SIZE - IdentityStyle.TAG_SIZE) / 2);
                y += h;
                bottoms.push(y);
                ++count;
            }
            if (techFirst == 0 && i < rows.length) {
                while (count > 1 && bottoms[count - 1] > pagedHeight) {
                    --count;
                    --i;
                }
                if (count == 1 && bottoms[0] > pagedHeight) {
                    IdentityStyle.fit(techRows[0].text, String(rows[0].value || ""), Math.max(24, pagedHeight - 12));
                    var clampedH:Number = Math.max(32, Math.ceil(techRows[0].text.textHeight) + 12);
                    techRows[0].text.height = clampedH - 4;
                    bottoms[0] = clampedH;
                }
            }
            for (var d:int = 0; d < count; ++d) {
                IdentityStyle.rect(techPanel.graphics, 0, bottoms[d] - 1, WIDTH, 1, IdentityStyle.LINE_DIM);
            }
            for (var j:int = count; j < techRows.length; ++j) {
                techRows[j].key.visible = techRows[j].text.visible = false;
            }

            techNext = i < rows.length ? i : 0;
            techNav.visible = techFirst > 0 || techNext > 0;
            if (techNav.visible) {
                techNav.y = pagedHeight + 2;
                var range:String = (techFirst + 1) + " - " + i + " / " + rows.length;
                IdentityStyle.setText(techCaption, range + (techNext ? "    NEXT" : "    FIRST") + "    [RIGHT]  >");
                IdentityStyle.centerLabel(techCaption, TECH_NAV_H);
            }
        }

        // Feedback from the last action wins over the standing description.
        private function renderHelp(description:String, color:uint):void
        {
            var feedback:String = String(state.feedbackBanner || "");
            var text:String = feedback.length ? feedback : description;
            helpLine.visible = helpText.visible = text.length > 0;
            if (!text.length) return;
            IdentityStyle.setColor(helpText, feedback.length ? (state.feedbackError ? IdentityStyle.ERR : IdentityStyle.TEXT) : color);
            IdentityStyle.fit(helpText, text, IdentityStyle.VALUE_SIZE * 2.7);
        }

        // Thin track on the left of the list, as in the native menus.
        private function paintScroll(top:Number, trackH:Number, offset:int, shown:int, total:int):void
        {
            var g:Graphics = scrollBar.graphics;
            g.clear();
            if (total <= shown || shown <= 0) return;
            var thumb:Number = Math.max(36, trackH * shown / total);
            IdentityStyle.rect(g, 0, top, 3, trackH, IdentityStyle.LINE_DIM);
            IdentityStyle.rect(g, 0, top + (trackH - thumb) * Math.min(1, offset / (total - shown)), 3, thumb, IdentityStyle.TEXT);
        }

        private function renderStage():void
        {
            var hasNpc:Boolean = Boolean(state.previewHasNpc);
            var npcName:String = String(state.previewNpcName || "");
            var look:String = String(state.previewLookName || "");
            var makeup:String = state.previewAvmPending ? "Makeup appears when you close" : "";
            // A person's own page already carries their name and look.
            var ownPage:Boolean = inDetail && !inPacks;
            card.visible = hasNpc && npcName.length > 0 && (!ownPage || makeup.length > 0);
            if (card.visible) {
                cardTitle.visible = !ownPage;
                IdentityStyle.fit(cardTitle, npcName.toUpperCase());
                cardText.y = ownPage ? 10 : (CONFIG::largeText ? 50 : 46);
                IdentityStyle.fit(cardText, ownPage ? makeup : (makeup.length ? look + "  ·  " + makeup : look));
                var w:Number = Math.ceil(Math.max(ownPage ? 0 : cardTitle.textWidth, cardText.textWidth)) + 44;
                card.x = RIGHT_EDGE - w;
                card.graphics.clear();
                IdentityStyle.rect(card.graphics, 0, 0, w, cardText.y + Math.ceil(cardText.textHeight) + 16, IdentityStyle.PANEL, 0.8);
            }

            var status:String = "";
            if (!CONFIG::previewMode) {
                if (!hasNpc) {
                    status = "SELECT A PERSON TO PREVIEW";
                } else {
                    switch (int(state.previewState)) {
                        case 0: status = "LOAD A SAVE TO PREVIEW"; break;
                        case 2: status = "LOADING PREVIEW"; break;
                        case 4: status = "NO PREVIEW AVAILABLE"; break;
                    }
                }
            }
            stageStatus.visible = stageStatusBack.visible = status.length > 0;
            if (status.length) {
                IdentityStyle.setText(stageStatus, status);
                var statusW:Number = Math.ceil(stageStatus.textWidth) + 48;
                stageStatusBack.graphics.clear();
                IdentityStyle.rect(stageStatusBack.graphics, PANEL_W + (1920 - PANEL_W - statusW) / 2, stageStatus.y - 12,
                    statusW, Math.ceil(stageStatus.textHeight) + 28, IdentityStyle.PANEL, 0.8);
            }
        }

        // ---- Mouse ----

        private function onViewportMouseDown(e:MouseEvent):void
        {
            if (!stage) return;
            dragging = true;
            lastDrag = globalToLocal(new Point(e.stageX, e.stageY));
            dragStage = stage;
            dragStage.addEventListener(MouseEvent.MOUSE_MOVE, onViewportMouseMove, true);
            dragStage.addEventListener(MouseEvent.MOUSE_UP, onViewportMouseUp, true);
            dragStage.addEventListener(Event.DEACTIVATE, onViewportDeactivate);
            dragStage.addEventListener(Event.MOUSE_LEAVE, onViewportDeactivate);
        }

        private function onViewportMouseMove(e:MouseEvent):void
        {
            if (!dragging) return;
            var pt:Point = globalToLocal(new Point(e.stageX, e.stageY));
            var dx:Number = (pt.x - lastDrag.x) * 0.009;
            var dy:Number = (lastDrag.y - pt.y) * 0.004;
            lastDrag = pt;
            if (code && code.orbit) code.orbit(dx, dy, 0);
        }

        private function onViewportMouseUp(e:MouseEvent):void { endDrag(); }
        private function onViewportDeactivate(e:Event):void { endDrag(); }

        private function endDrag():void
        {
            dragging = false;
            if (dragStage) {
                dragStage.removeEventListener(MouseEvent.MOUSE_MOVE, onViewportMouseMove, true);
                dragStage.removeEventListener(MouseEvent.MOUSE_UP, onViewportMouseUp, true);
                dragStage.removeEventListener(Event.DEACTIVATE, onViewportDeactivate);
                dragStage.removeEventListener(Event.MOUSE_LEAVE, onViewportDeactivate);
                dragStage = null;
            }
        }

        private function onViewportWheel(e:MouseEvent):void
        {
            if (code && code.orbit && e.delta != 0) code.orbit(0, 0, e.delta > 0 ? 0.16 : -0.16);
        }

        private function onPanelWheel(e:MouseEvent):void
        {
            if (e.delta != 0) dispatch("scroll", e.delta > 0 ? "-2" : "2");
        }

        private function onTabClick(e:MouseEvent):void { dispatch("tab", e.currentTarget.name); }
        private function onToggleTabClick(e:MouseEvent):void { dispatch("toggleTab"); }
        private function onCloseClick(e:MouseEvent):void { backOrClose(); }
        private function onAcceptClick(e:MouseEvent):void { dispatch("activate"); }
        private function onTechnicalClick(e:MouseEvent):void { dispatch("toggleTechnical"); }

        private function onHeadingClick(e:MouseEvent):void
        {
            dispatch(inDetail ? "back" : "clearPackFilter");
        }

        private function onListRowOver(e:MouseEvent):void
        {
            var item:int = listSlots[int(e.currentTarget.name)].itemIndex;
            if (item >= 0) dispatch("hoverRow", String(item));
        }

        private function onListRowClick(e:MouseEvent):void
        {
            var item:int = listSlots[int(e.currentTarget.name)].itemIndex;
            if (item >= 0) dispatch("openRow", String(item));
        }

        private function onChoiceOver(e:MouseEvent):void
        {
            var index:int = choiceSlots[int(e.currentTarget.name)].index;
            if (index >= 0) dispatch("hoverChoice", String(index));
        }

        private function onChoiceClick(e:MouseEvent):void
        {
            var index:int = choiceSlots[int(e.currentTarget.name)].index;
            if (index >= 0) dispatch("clickChoice", String(index));
        }
    }
}
