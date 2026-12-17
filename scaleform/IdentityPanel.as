package
{
    import flash.display.Graphics;
    import flash.display.Sprite;
    import flash.display.Stage;
    import flash.events.MouseEvent;
    import flash.geom.Point;
    import flash.text.TextField;

    public final class IdentityPanel extends Sprite
    {
        private static const SIDEBAR_W:int = 700;
        private static const PAD_X:int = 36;
        private static const CONTENT_W:int = 620;
        private static const HEADER_H:int = 124;
        private static const FOOTER_Y:int = 996;
        private static const FOOTER_H:int = 84;
        private static const VISIBLE_ROWS:int = 12;
        private static const ROW_H:int = 66;
        private static const ROW_GAP:int = 4;
        private static const LIST_TOP:int = 138;
        private static const VISIBLE_CHOICES:int = 6;
        private static const CHOICE_H:int = 58;
        private static const CHOICE_GAP:int = 4;
        private static const TECH_KEY_W:int = 152;
        private static const TECH_ROW_H:int = CONFIG::largeText ? 34 : 30;
        private static const TECH_ROW_GAP:int = 2;

        private var code:Object;
        private var onClose:Function;
        private var state:Object;
        private var gamepad:Boolean = false;
        private var firstPoll:Boolean = true;
        private var hoveredRow:int = -1;
        private var hoveredChoice:int = -1;

        // 3D viewport drag state
        private var viewport:Sprite;
        private var dragging:Boolean = false;
        private var dragStage:Stage;
        private var lastDrag:Point;

        // Left sidebar layers
        private var sidebarLayer:Sprite;
        private var menuTitleText:TextField;
        private var menuMetaText:TextField;
        private var tabLeftCap:Sprite;
        private var tabLeftCapLabel:TextField;
        private var tabRightCap:Sprite;
        private var tabRightCapLabel:TextField;
        private var tabButtons:Array = [];

        // List view
        private var listView:Sprite;
        private var packFilterChip:Sprite;
        private var packFilterLabel:TextField;
        private var listSlots:Array = [];
        private var listEmptyTitle:TextField;
        private var listEmptySub:TextField;
        private var scrollTrack:Sprite;
        private var scrollThumb:Sprite;

        // Detail drawer (inside left sidebar, keeping 3D stage clear)
        private var detailView:Sprite;
        private var backRow:Sprite;
        private var backRowLabel:TextField;
        private var detailTitle:TextField;
        private var detailStatusMark:Sprite;
        private var detailSubtitle:TextField;
        private var detailDivider:Sprite;
        private var attentionBox:Sprite;
        private var attentionText:TextField;
        private var feedbackText:TextField;
        private var choicesHeaderRow:Sprite;
        private var choicesHeading:TextField;
        private var choiceSlots:Array = [];
        private var techPanel:Sprite;
        private var techRows:Array = [];

        // Vanilla Starfield full-width bottom action bar
        private var footerLayer:Sprite;
        private var footerPrompts:Array = [];
        private var stagePromptRight:Sprite;
        private var stagePromptCap:Sprite;
        private var stagePromptCapLbl:TextField;
        private var stagePromptTextLbl:TextField;

        // Right-stage subtle Starfield frame & nameplate
        private var stageOverlay:Sprite;
        private var stageStatusText:TextField;
        private var stageCaptionBg:Sprite;
        private var stageCaptionTitle:TextField;
        private var stageCaptionSub:TextField;

        public function IdentityPanel(nativeCode:Object, closeFn:Function)
        {
            code = nativeCode;
            onClose = closeFn;
            buildStageViewport();
            buildSidebarChrome();
            buildHeader();
            buildListView();
            buildDetailView();
            buildStageOverlay();
            buildFooter();
        }

        public function advance():void
        {
            if (!code || !code.pollState) return;
            var res:Object = code.pollState(firstPoll);
            firstPoll = false;
            if (!res) return;
            var newPad:Boolean = Boolean(res.gamepad);
            if (newPad != gamepad) {
                gamepad = newPad;
                paintTabCaps();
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
                if (name == "Cancel") {
                    if (!dispatch("back", "")) {
                        closeMenu();
                    }
                }
                return true;
            }

            switch (name) {
                case "Up": dispatch("move", "-1"); break;
                case "Down": dispatch("move", "1"); break;
                case "PageUp": dispatch("move", "-5"); break;
                case "PageDown": dispatch("move", "5"); break;
                case "Left":
                    if (state && int(state.mode) == 1) dispatch("back", "");
                    else dispatch("tab", "0");
                    break;
                case "Right":
                    if (state && int(state.mode) == 0) dispatch("activate", "");
                    break;
                case "LShoulder":
                case "RShoulder":
                    dispatch("toggleTab", "");
                    break;
                case "YButton":
                    if (state && int(state.mode) == 1) dispatch("toggleTechnical", "");
                    break;
                case "Accept":
                    dispatch("activate", "");
                    break;
            }
            return true;
        }

        public function dispose():void
        {
            endDrag();
        }

        private function closeMenu():void
        {
            endDrag();
            if (onClose != null) onClose();
        }

        private function dispatch(cmd:String, arg:String = ""):Boolean
        {
            if (code && code.command) {
                return Boolean(code.command(cmd, arg));
            }
            return false;
        }

        private function fillRect(target:Sprite, x:Number, y:Number, w:Number, h:Number, color:uint, alpha:Number = 1):void
        {
            target.graphics.beginFill(color, alpha);
            target.graphics.drawRect(x, y, w, h);
            target.graphics.endFill();
        }

        private function strokeRect(target:Sprite, x:Number, y:Number, w:Number, h:Number, color:uint, thickness:Number = 1, alpha:Number = 1):void
        {
            target.graphics.lineStyle(thickness, color, alpha);
            target.graphics.drawRect(x, y, w, h);
            target.graphics.lineStyle();
        }

        private function drawPromptCap(g:Graphics, label:TextField, text:String, h:Number, isPad:Boolean):Number
        {
            g.clear();
            var w:Number;
            if (isPad) {
                if (text.length <= 1) {
                    w = h;
                    g.lineStyle(1.6, IdentityStyle.TEXT, 0.92);
                    g.beginFill(IdentityStyle.PANEL_DARK, 0.72);
                    g.drawCircle(w * 0.5, h * 0.5, h * 0.44);
                    g.endFill();
                } else {
                    w = Math.max(h + 12, 18 + text.length * 10);
                    g.lineStyle(1.6, IdentityStyle.TEXT, 0.92);
                    g.beginFill(IdentityStyle.PANEL_DARK, 0.72);
                    g.drawRoundRect(0, 2, w, h - 4, h - 4, h - 4);
                    g.endFill();
                }
            } else {
                w = Math.max(h + 4, 20 + text.length * 10);
                g.lineStyle(1.4, IdentityStyle.BORDER_LIGHT, 1);
                g.beginFill(IdentityStyle.PANEL_DARK, 0.65);
                g.drawRoundRect(0, 2, w, h - 4, 10, 10);
                g.endFill();
            }
            g.lineStyle();
            label.width = w;
            IdentityStyle.setColor(label, IdentityStyle.TEXT);
            IdentityStyle.setText(label, text);
            IdentityStyle.centerLabel(label, h);
            return w;
        }

        private function buildStageViewport():void
        {
            viewport = new Sprite();
            viewport.x = SIDEBAR_W;
            viewport.y = 0;
            if (CONFIG::previewMode) {
                fillRect(viewport, 0, 0, 1920 - SIDEBAR_W, 1080, 0x0C1B23, 1);
                fillRect(viewport, 0, 0, 1920 - SIDEBAR_W, 48, 0x09141A, 1);
                // Soft centered placeholder studio bust
                viewport.graphics.beginFill(0x1E2D36, 0.95);
                viewport.graphics.drawRoundRect(416, 510, 388, 490, 130, 130);
                viewport.graphics.endFill();
                viewport.graphics.beginFill(0xC5B2A3, 0.92);
                viewport.graphics.drawEllipse(516, 224, 188, 236);
                viewport.graphics.endFill();
                viewport.graphics.beginFill(0x766659, 0.95);
                viewport.graphics.drawEllipse(504, 182, 212, 138);
                viewport.graphics.endFill();
            } else {
                fillRect(viewport, 0, 0, 1920 - SIDEBAR_W + 4096, FOOTER_Y, 0x000000, 0.001);
            }
            viewport.addEventListener(MouseEvent.MOUSE_DOWN, onViewportMouseDown);
            viewport.addEventListener(MouseEvent.MOUSE_WHEEL, onViewportWheel);
            addChild(viewport);
        }

        private function buildSidebarChrome():void
        {
            sidebarLayer = new Sprite();
            addChild(sidebarLayer);
            // Oversized left bleed keeps ultrawide ShowAll margins seamless.
            fillRect(sidebarLayer, -4096, -4096, SIDEBAR_W + 4096, 9272, IdentityStyle.SIDEBAR_BG, 0.94);
            fillRect(sidebarLayer, SIDEBAR_W - 1, 0, 1, FOOTER_Y, IdentityStyle.BORDER, 1);
            fillRect(sidebarLayer, 0, HEADER_H, SIDEBAR_W, 1, IdentityStyle.BORDER, 1);
            IdentityStyle.drawConstellationStripe(sidebarLayer.graphics, PAD_X, 62, CONTENT_W);
        }

        private function buildHeader():void
        {
            menuTitleText = IdentityStyle.field("IDENTITY", PAD_X, CONFIG::largeText ? 15 : 20, 300, 42, IdentityStyle.MENU_TITLE_SIZE, IdentityStyle.TEXT, false, true);
            sidebarLayer.addChild(menuTitleText);

            menuMetaText = IdentityStyle.field("", PAD_X + 300, 29, CONTENT_W - 300, 26, IdentityStyle.SMALL_SIZE, IdentityStyle.MUTED, false, true);
            IdentityStyle.align(menuMetaText, "right");
            sidebarLayer.addChild(menuMetaText);

            // Vanilla Starfield tab strip: [Q/LB]  [PEOPLE]  [PACKS]  [E/RB]
            tabLeftCap = new Sprite();
            tabLeftCap.x = PAD_X;
            tabLeftCap.y = 77;
            tabLeftCap.buttonMode = true;
            tabLeftCap.mouseChildren = false;
            tabLeftCap.addEventListener(MouseEvent.CLICK, onToggleTabClick);
            sidebarLayer.addChild(tabLeftCap);
            tabLeftCapLabel = IdentityStyle.field("Q", 0, 0, 44, 34, IdentityStyle.SMALL_SIZE, IdentityStyle.TEXT, false, true);
            IdentityStyle.align(tabLeftCapLabel, "center");
            tabLeftCap.addChild(tabLeftCapLabel);

            tabRightCap = new Sprite();
            tabRightCap.y = 77;
            tabRightCap.buttonMode = true;
            tabRightCap.mouseChildren = false;
            tabRightCap.addEventListener(MouseEvent.CLICK, onToggleTabClick);
            sidebarLayer.addChild(tabRightCap);
            tabRightCapLabel = IdentityStyle.field("E", 0, 0, 44, 34, IdentityStyle.SMALL_SIZE, IdentityStyle.TEXT, false, true);
            IdentityStyle.align(tabRightCapLabel, "center");
            tabRightCap.addChild(tabRightCapLabel);

            var names:Array = ["PEOPLE", "PACKS"];
            for (var i:int = 0; i < 2; ++i) {
                var btn:Sprite = new Sprite();
                btn.y = 77;
                btn.name = String(i);
                btn.buttonMode = true;
                btn.mouseChildren = false;
                btn.addEventListener(MouseEvent.CLICK, onTabClick);
                sidebarLayer.addChild(btn);
                var lbl:TextField = IdentityStyle.field(names[i], 0, 0, 240, 34, IdentityStyle.TAB_SIZE, IdentityStyle.TEXT, false, true);
                IdentityStyle.align(lbl, "center");
                btn.addChild(lbl);
                tabButtons.push({ clip: btn, label: lbl, width: 240 });
            }

            paintTabCaps();
        }

        private function paintTabCaps():void
        {
            var capH:Number = 34;
            var leftW:Number = drawPromptCap(tabLeftCap.graphics, tabLeftCapLabel, gamepad ? "LB" : "Q", capH, gamepad);
            var rightW:Number = drawPromptCap(tabRightCap.graphics, tabRightCapLabel, gamepad ? "RB" : "E", capH, gamepad);

            var gap:Number = 10;
            var avail:Number = CONTENT_W - leftW - rightW - gap * 3;
            var tabW:Number = Math.floor(avail / 2);

            tabLeftCap.x = PAD_X;
            tabButtons[0].clip.x = PAD_X + leftW + gap;
            tabButtons[0].width = tabW;
            tabButtons[0].label.width = tabW;

            tabButtons[1].clip.x = tabButtons[0].clip.x + tabW + gap;
            tabButtons[1].width = tabW;
            tabButtons[1].label.width = tabW;

            tabRightCap.x = PAD_X + CONTENT_W - rightW;

            if (state) {
                paintTabs(int(state.tab));
            }
        }

        private function paintTabs(activeIndex:int):void
        {
            var tabH:Number = 34;
            for (var t:int = 0; t < 2; ++t) {
                var tb:Object = tabButtons[t];
                var activeTab:Boolean = (t == activeIndex);
                tb.clip.graphics.clear();
                if (activeTab) {
                    fillRect(tb.clip, 0, 0, tb.width, tabH, IdentityStyle.SEL_FILL, 1);
                } else {
                    fillRect(tb.clip, 0, 0, tb.width, tabH, IdentityStyle.ROW_BG, 0.72);
                    strokeRect(tb.clip, 0, 0, tb.width, tabH, IdentityStyle.BORDER, 1);
                }
                IdentityStyle.setColor(tb.label, activeTab ? IdentityStyle.SEL_TEXT : IdentityStyle.MUTED);
                IdentityStyle.centerLabel(tb.label, tabH);
            }
        }

        private function buildListView():void
        {
            listView = new Sprite();
            sidebarLayer.addChild(listView);
            listView.addEventListener(MouseEvent.MOUSE_WHEEL, onSidebarWheel);

            packFilterChip = new Sprite();
            packFilterChip.x = PAD_X;
            packFilterChip.y = LIST_TOP;
            packFilterChip.buttonMode = true;
            packFilterChip.mouseChildren = false;
            packFilterChip.visible = false;
            packFilterChip.addEventListener(MouseEvent.CLICK, onClearPackFilterClick);
            listView.addChild(packFilterChip);
            packFilterLabel = IdentityStyle.field("", 14, 7, CONTENT_W - 28, 24, IdentityStyle.SMALL_SIZE, IdentityStyle.TEXT, false, true);
            packFilterChip.addChild(packFilterLabel);

            for (var i:int = 0; i < VISIBLE_ROWS; ++i) {
                var slot:Sprite = new Sprite();
                slot.x = PAD_X;
                slot.y = LIST_TOP + i * (ROW_H + ROW_GAP);
                slot.name = String(i);
                slot.mouseChildren = false;
                slot.addEventListener(MouseEvent.CLICK, onListRowClick);
                slot.addEventListener(MouseEvent.ROLL_OVER, onListRowOver);
                slot.addEventListener(MouseEvent.ROLL_OUT, onListRowOut);
                listView.addChild(slot);

                var headerLbl:TextField = IdentityStyle.field("", 0, 28, CONTENT_W, 24, IdentityStyle.SECTION_SIZE, IdentityStyle.MUTED, false, true);
                var titleLbl:TextField = IdentityStyle.field("", 36, 8, 430, 30, IdentityStyle.ROW_TITLE_SIZE, IdentityStyle.TEXT);
                var subLbl:TextField = IdentityStyle.field("", 36, CONFIG::largeText ? 38 : 37, 430, 24, IdentityStyle.SUB_SIZE, IdentityStyle.MUTED);
                var tagLbl:TextField = IdentityStyle.field("", 470, 20, 118, 26, IdentityStyle.SMALL_SIZE, IdentityStyle.INFO, false, true);
                IdentityStyle.align(tagLbl, "right");

                slot.addChild(headerLbl);
                slot.addChild(titleLbl);
                slot.addChild(subLbl);
                slot.addChild(tagLbl);
                slot.visible = false;

                listSlots.push({
                    clip: slot,
                    header: headerLbl,
                    title: titleLbl,
                    sub: subLbl,
                    tag: tagLbl,
                    isHeader: false,
                    itemIndex: -1
                });
            }

            listEmptyTitle = IdentityStyle.field("", PAD_X, 390, CONTENT_W, 36, IdentityStyle.ROW_TITLE_SIZE, IdentityStyle.TEXT, false, true);
            IdentityStyle.align(listEmptyTitle, "center");
            listEmptyTitle.visible = false;
            listView.addChild(listEmptyTitle);

            listEmptySub = IdentityStyle.field("", PAD_X + 20, 432, CONTENT_W - 40, 80, IdentityStyle.BODY_SIZE, IdentityStyle.MUTED, true);
            IdentityStyle.align(listEmptySub, "center");
            listEmptySub.visible = false;
            listView.addChild(listEmptySub);

            scrollTrack = new Sprite();
            scrollTrack.x = SIDEBAR_W - 18;
            scrollTrack.y = LIST_TOP;
            fillRect(scrollTrack, 0, 0, 6, FOOTER_Y - LIST_TOP - 16, IdentityStyle.SCROLL_TRACK, 1);
            listView.addChild(scrollTrack);

            scrollThumb = new Sprite();
            scrollThumb.x = SIDEBAR_W - 18;
            scrollThumb.y = LIST_TOP;
            listView.addChild(scrollThumb);
        }

        private function buildDetailView():void
        {
            detailView = new Sprite();
            detailView.visible = false;
            detailView.addEventListener(MouseEvent.MOUSE_WHEEL, onSidebarWheel);
            sidebarLayer.addChild(detailView);

            backRow = new Sprite();
            backRow.x = PAD_X;
            backRow.y = 136;
            backRow.buttonMode = true;
            backRow.mouseChildren = false;
            backRow.addEventListener(MouseEvent.CLICK, onDetailBackClick);
            detailView.addChild(backRow);
            backRowLabel = IdentityStyle.field("", 18, 4, 240, 26, IdentityStyle.SMALL_SIZE, IdentityStyle.MUTED, false, true);
            backRow.addChild(backRowLabel);

            detailTitle = IdentityStyle.field("", PAD_X, CONFIG::largeText ? 164 : 170, CONTENT_W, 44, IdentityStyle.DETAIL_TITLE_SIZE, IdentityStyle.TEXT, false, true);
            detailView.addChild(detailTitle);

            detailStatusMark = new Sprite();
            detailStatusMark.x = PAD_X;
            detailStatusMark.y = 218;
            detailView.addChild(detailStatusMark);

            detailSubtitle = IdentityStyle.field("", PAD_X + 20, 214, CONTENT_W - 20, 26, IdentityStyle.SUB_SIZE, IdentityStyle.MUTED, false, true);
            detailView.addChild(detailSubtitle);

            detailDivider = new Sprite();
            detailDivider.x = PAD_X;
            detailDivider.y = 246;
            fillRect(detailDivider, 0, 0, CONTENT_W, 1, IdentityStyle.BORDER, 1);
            detailView.addChild(detailDivider);

            attentionBox = new Sprite();
            attentionBox.x = PAD_X;
            attentionBox.y = 258;
            attentionBox.visible = false;
            detailView.addChild(attentionBox);
            attentionText = IdentityStyle.field("", 24, 10, CONTENT_W - 38, 56, IdentityStyle.SUB_SIZE, IdentityStyle.WARN, true);
            attentionBox.addChild(attentionText);

            feedbackText = IdentityStyle.field("", PAD_X, 258, CONTENT_W, 26, IdentityStyle.SUB_SIZE, IdentityStyle.OK);
            feedbackText.visible = false;
            detailView.addChild(feedbackText);

            choicesHeaderRow = new Sprite();
            choicesHeaderRow.x = PAD_X;
            choicesHeaderRow.y = 264;
            detailView.addChild(choicesHeaderRow);
            choicesHeading = IdentityStyle.field("", 0, 0, CONTENT_W, 24, IdentityStyle.SECTION_SIZE, IdentityStyle.MUTED, false, true);
            choicesHeaderRow.addChild(choicesHeading);

            for (var c:int = 0; c < VISIBLE_CHOICES; ++c) {
                var cRow:Sprite = new Sprite();
                cRow.x = PAD_X;
                cRow.y = 296 + c * (CHOICE_H + CHOICE_GAP);
                cRow.name = String(c);
                cRow.buttonMode = true;
                cRow.mouseChildren = false;
                cRow.addEventListener(MouseEvent.CLICK, onChoiceClick);
                cRow.addEventListener(MouseEvent.ROLL_OVER, onChoiceOver);
                cRow.addEventListener(MouseEvent.ROLL_OUT, onChoiceOut);
                detailView.addChild(cRow);

                var cLbl:TextField = IdentityStyle.field("", 36, 7, 456, 28, IdentityStyle.ROW_TITLE_SIZE, IdentityStyle.TEXT);
                var cSub:TextField = IdentityStyle.field("", 36, CONFIG::largeText ? 34 : 33, 456, 24, IdentityStyle.SMALL_SIZE, IdentityStyle.MUTED);
                var cTag:TextField = IdentityStyle.field("", 496, 17, 108, 24, IdentityStyle.SMALL_SIZE, IdentityStyle.OK, false, true);
                IdentityStyle.align(cTag, "right");
                cRow.addChild(cLbl);
                cRow.addChild(cSub);
                cRow.addChild(cTag);
                cRow.visible = false;

                choiceSlots.push({ clip: cRow, label: cLbl, sub: cSub, tag: cTag, dataIndex: -1 });
            }

            // Starfield Database (AlmanacMenu) style two-column technical readout table
            techPanel = new Sprite();
            techPanel.x = PAD_X;
            techPanel.y = 660;
            techPanel.visible = false;
            detailView.addChild(techPanel);
            for (var t:int = 0; t < 8; ++t) {
                var ry:int = 6 + t * (TECH_ROW_H + TECH_ROW_GAP);
                var tLbl:TextField = IdentityStyle.field("", 12, ry + 4, TECH_KEY_W - 20, TECH_ROW_H - 4, IdentityStyle.SMALL_SIZE, IdentityStyle.MUTED, false, true);
                var tVal:TextField = IdentityStyle.field("", TECH_KEY_W + 14, ry + 4, CONTENT_W - TECH_KEY_W - 26, TECH_ROW_H - 4, IdentityStyle.SMALL_SIZE, IdentityStyle.TEXT);
                techPanel.addChild(tLbl);
                techPanel.addChild(tVal);
                techRows.push({ label: tLbl, value: tVal });
            }
        }

        private function buildStageOverlay():void
        {
            stageOverlay = new Sprite();
            stageOverlay.mouseEnabled = false;
            stageOverlay.mouseChildren = false;
            addChild(stageOverlay);

            // Subtle studio corner brackets around the right 3D portrait aperture
            IdentityStyle.drawStageBrackets(stageOverlay.graphics, 728, 36, 1160, 932);

            stageStatusText = IdentityStyle.field("", SIDEBAR_W + 80, 470, 1920 - SIDEBAR_W - 160, 60, IdentityStyle.BODY_SIZE, IdentityStyle.MUTED, true, true);
            IdentityStyle.align(stageStatusText, "center");
            stageStatusText.visible = false;
            stageOverlay.addChild(stageStatusText);

            stageCaptionBg = new Sprite();
            stageCaptionBg.x = 1462;
            stageCaptionBg.y = 880;
            stageCaptionBg.visible = false;
            stageOverlay.addChild(stageCaptionBg);
            fillRect(stageCaptionBg, 0, 0, 412, 74, IdentityStyle.SIDEBAR_BG, 0.80);
            strokeRect(stageCaptionBg, 0, 0, 412, 74, IdentityStyle.BORDER, 1, 0.9);
            fillRect(stageCaptionBg, 408, 0, 4, 74, IdentityStyle.ORNAMENT_GOLD, 0.9);

            stageCaptionTitle = IdentityStyle.field("", 16, 10, 378, 30, IdentityStyle.ROW_TITLE_SIZE, IdentityStyle.TEXT, false, true);
            IdentityStyle.align(stageCaptionTitle, "right");
            stageCaptionSub = IdentityStyle.field("", 16, CONFIG::largeText ? 42 : 41, 378, 24, IdentityStyle.SUB_SIZE, IdentityStyle.MUTED);
            IdentityStyle.align(stageCaptionSub, "right");
            stageCaptionBg.addChild(stageCaptionTitle);
            stageCaptionBg.addChild(stageCaptionSub);
        }

        private function makeFooterItem(clickable:Boolean, onClickFn:Function = null):Object
        {
            var holder:Sprite = new Sprite();
            holder.y = 24;
            holder.mouseChildren = false;
            if (clickable && onClickFn != null) {
                holder.buttonMode = true;
                holder.addEventListener(MouseEvent.CLICK, onClickFn);
            }
            footerLayer.addChild(holder);

            var cap:Sprite = new Sprite();
            holder.addChild(cap);
            var capLbl:TextField = IdentityStyle.field("", 0, 0, 64, 34, IdentityStyle.SMALL_SIZE, IdentityStyle.TEXT, false, true);
            IdentityStyle.align(capLbl, "center");
            cap.addChild(capLbl);

            var textLbl:TextField = IdentityStyle.field("", 0, 0, 260, 34, IdentityStyle.SUB_SIZE, IdentityStyle.TEXT, false, true);
            holder.addChild(textLbl);

            return { holder: holder, cap: cap, capLbl: capLbl, textLbl: textLbl };
        }

        private function buildFooter():void
        {
            footerLayer = new Sprite();
            footerLayer.y = FOOTER_Y;
            addChild(footerLayer);

            // Full-width Starfield bottom bar with ultrawide bleed
            fillRect(footerLayer, -4096, 0, 1920 + 8192, FOOTER_H + 1024, IdentityStyle.FOOTER_BG, 0.92);
            fillRect(footerLayer, -4096, 0, 1920 + 8192, 1, IdentityStyle.BORDER, 1);

            // 0: Primary Back / Close button
            footerPrompts.push(makeFooterItem(true, onCloseClick));
            // 1: Select / Toggle prompt
            footerPrompts.push(makeFooterItem(false));
            // 2: Context prompt (Technical details in detail mode, Switch tab in list mode)
            footerPrompts.push(makeFooterItem(true, onContextPromptClick));

            stagePromptRight = new Sprite();
            stagePromptRight.y = 24;
            stagePromptRight.mouseEnabled = false;
            stagePromptRight.mouseChildren = false;
            footerLayer.addChild(stagePromptRight);
            stagePromptCap = new Sprite();
            stagePromptRight.addChild(stagePromptCap);
            stagePromptCapLbl = IdentityStyle.field("", 0, 0, 80, 34, IdentityStyle.SMALL_SIZE, IdentityStyle.TEXT, false, true);
            IdentityStyle.align(stagePromptCapLbl, "center");
            stagePromptCap.addChild(stagePromptCapLbl);
            stagePromptTextLbl = IdentityStyle.field("", 0, 0, 320, 34, IdentityStyle.SUB_SIZE, IdentityStyle.MUTED, false, true);
            stagePromptRight.addChild(stagePromptTextLbl);

            paintFooter();
        }

        private function layoutFooterItem(item:Object, x:Number, keyText:String, labelText:String, labelColor:uint):Number
        {
            var capH:Number = 34;
            item.holder.visible = true;
            item.holder.x = x;
            var capW:Number = drawPromptCap(item.cap.graphics, item.capLbl, keyText, capH, gamepad);
            item.textLbl.x = capW + 10;
            IdentityStyle.setColor(item.textLbl, labelColor);
            IdentityStyle.setText(item.textLbl, labelText);
            item.textLbl.width = Math.min(260, Math.ceil(item.textLbl.textWidth) + 12);
            IdentityStyle.centerLabel(item.textLbl, capH);
            var totalW:Number = item.textLbl.x + item.textLbl.width;
            item.holder.graphics.clear();
            fillRect(item.holder, 0, 0, totalW, capH, 0x000000, 0.001);
            return x + totalW + 28;
        }

        private function paintFooter():void
        {
            var pending:int = state ? int(state.pendingChanges) : 0;
            var inDetail:Boolean = state && int(state.mode) == 1;

            var cursorX:Number = PAD_X;
            if (inDetail) {
                cursorX = layoutFooterItem(footerPrompts[0], cursorX, gamepad ? "B" : "ESC", "BACK", IdentityStyle.TEXT);
                cursorX = layoutFooterItem(footerPrompts[1], cursorX, gamepad ? "A" : "ENTER", "SELECT", IdentityStyle.MUTED);
                cursorX = layoutFooterItem(footerPrompts[2], cursorX, gamepad ? "Y" : "T", "TECHNICAL", IdentityStyle.MUTED);
            } else {
                var closeText:String = pending > 0 ? ("APPLY & CLOSE (" + pending + ")") : "CLOSE";
                var closeCol:uint = pending > 0 ? IdentityStyle.ORNAMENT_GOLD : IdentityStyle.TEXT;
                cursorX = layoutFooterItem(footerPrompts[0], cursorX, gamepad ? "B" : "ESC", closeText, closeCol);
                cursorX = layoutFooterItem(footerPrompts[1], cursorX, gamepad ? "A" : "ENTER", "INSPECT", IdentityStyle.MUTED);
                cursorX = layoutFooterItem(footerPrompts[2], cursorX, gamepad ? "LB/RB" : "Q/E", "SWITCH TAB", IdentityStyle.MUTED);
            }

            // Right-side 3D stage control prompt
            var capH:Number = 34;
            var rKey:String = gamepad ? "RS" : "DRAG";
            var rLabel:String = gamepad ? "ROTATE PREVIEW" : "ROTATE   \u00B7   SCROLL ZOOM";
            var rCapW:Number = drawPromptCap(stagePromptCap.graphics, stagePromptCapLbl, rKey, capH, gamepad);
            stagePromptTextLbl.x = rCapW + 10;
            IdentityStyle.setColor(stagePromptTextLbl, IdentityStyle.MUTED);
            IdentityStyle.setText(stagePromptTextLbl, rLabel);
            stagePromptTextLbl.width = Math.ceil(stagePromptTextLbl.textWidth) + 12;
            IdentityStyle.centerLabel(stagePromptTextLbl, capH);
            stagePromptRight.x = 1920 - 36 - (stagePromptTextLbl.x + stagePromptTextLbl.width);
        }

        private function render():void
        {
            if (!state) return;

            var tab:int = int(state.tab);
            var mode:int = int(state.mode);
            var pending:int = int(state.pendingChanges);
            var peopleCount:int = int(state.peopleCount);
            var packCount:int = int(state.packCount);

            if (pending > 0) {
                IdentityStyle.setColor(menuMetaText, IdentityStyle.ORNAMENT_GOLD);
                IdentityStyle.setText(menuMetaText, pending + (pending == 1 ? " PENDING CHANGE" : " PENDING CHANGES"));
            } else {
                IdentityStyle.setColor(menuMetaText, IdentityStyle.MUTED);
                IdentityStyle.setText(menuMetaText, peopleCount + " PEOPLE   \u00B7   " + packCount + " PACKS");
            }

            paintTabs(tab);
            paintFooter();

            listView.visible = (mode == 0);
            detailView.visible = (mode == 1);

            if (mode == 0) {
                renderList();
            } else {
                renderDetail();
            }

            renderStageOverlay();
        }

        private function renderList():void
        {
            var pf:String = state.packFilterFriendly ? String(state.packFilterFriendly) : "";
            packFilterChip.visible = (int(state.tab) == 0 && pf.length > 0);
            var listStartY:int = LIST_TOP;
            if (packFilterChip.visible) {
                packFilterChip.graphics.clear();
                fillRect(packFilterChip, 0, 0, CONTENT_W, 36, IdentityStyle.TBL_KEY_BG, 1);
                fillRect(packFilterChip, 0, 0, 4, 36, IdentityStyle.INFO, 1);
                strokeRect(packFilterChip, 0, 0, CONTENT_W, 36, IdentityStyle.BORDER_LIGHT, 1);
                IdentityStyle.fit(packFilterLabel, "FILTER: " + pf.toUpperCase() + "   (CLEAR)");
                IdentityStyle.centerLabel(packFilterLabel, 36);
                listStartY = LIST_TOP + 46;
            }

            var rows:Array = state.rows as Array;
            var total:int = int(state.flatTotal);
            var offset:int = int(state.flatOffset);
            var hasRows:Boolean = rows && rows.length > 0;

            listEmptyTitle.visible = !hasRows;
            listEmptySub.visible = !hasRows;
            if (!hasRows) {
                IdentityStyle.setText(listEmptyTitle, String(state.emptyTitle || "").toUpperCase());
                IdentityStyle.setText(listEmptySub, String(state.emptySubtitle || ""));
            }

            var maxRenderRows:int = packFilterChip.visible ? (VISIBLE_ROWS - 1) : VISIBLE_ROWS;
            for (var i:int = 0; i < VISIBLE_ROWS; ++i) {
                var slot:Object = listSlots[i];
                if (!hasRows || i >= rows.length || i >= maxRenderRows) {
                    slot.clip.visible = false;
                    slot.itemIndex = -1;
                    continue;
                }
                var data:Object = rows[i];
                slot.clip.visible = true;
                slot.clip.y = listStartY + i * (ROW_H + ROW_GAP);
                slot.clip.graphics.clear();

                if (data.isHeader) {
                    slot.isHeader = true;
                    slot.itemIndex = -1;
                    slot.clip.buttonMode = false;
                    slot.header.visible = true;
                    slot.header.y = (i == 0) ? 20 : 34;
                    slot.title.visible = false;
                    slot.sub.visible = false;
                    slot.tag.visible = false;
                    var hText:String = String(data.title || "").toUpperCase();
                    var isAttHeader:Boolean = (hText == "NEEDS ATTENTION");
                    IdentityStyle.setColor(slot.header, isAttHeader ? IdentityStyle.WARN : IdentityStyle.MUTED);
                    IdentityStyle.setText(slot.header, hText);
                    var ruleX:Number = Math.min(CONTENT_W - 20, slot.header.textWidth + 16);
                    var ruleY:Number = slot.header.y + Math.round(slot.header.textHeight * 0.5) + 2;
                    slot.clip.graphics.lineStyle(1, isAttHeader ? IdentityStyle.WARN : IdentityStyle.BORDER, isAttHeader ? 0.5 : 1);
                    slot.clip.graphics.moveTo(ruleX, ruleY);
                    slot.clip.graphics.lineTo(CONTENT_W, ruleY);
                    slot.clip.graphics.lineStyle();
                    continue;
                }

                slot.isHeader = false;
                slot.itemIndex = int(data.itemIndex);
                slot.clip.buttonMode = true;
                slot.header.visible = false;
                slot.title.visible = true;
                slot.sub.visible = true;
                slot.tag.visible = true;

                var isSel:Boolean = Boolean(data.selected);
                var isHov:Boolean = (hoveredRow == i);
                var isAct:Boolean = Boolean(data.active);
                var isAtt:Boolean = Boolean(data.needsAttention);

                if (isSel) {
                    fillRect(slot.clip, 0, 0, CONTENT_W, ROW_H, IdentityStyle.SEL_FILL, 1);
                    fillRect(slot.clip, 0, 0, 4, ROW_H, isAtt ? IdentityStyle.WARN_ON_SEL : IdentityStyle.ORNAMENT_GOLD, 1);
                } else if (isHov) {
                    fillRect(slot.clip, 0, 0, CONTENT_W, ROW_H, IdentityStyle.ROW_HOVER, 0.96);
                } else {
                    fillRect(slot.clip, 0, 0, CONTENT_W, ROW_H, IdentityStyle.ROW_BG, 0.88);
                }

                // Subtle Starfield status diamond on left edge of row
                var dColor:uint;
                var dFilled:Boolean = isAct || isAtt;
                if (isAtt) {
                    dColor = isSel ? IdentityStyle.WARN_ON_SEL : IdentityStyle.WARN;
                } else if (isAct) {
                    dColor = isSel ? IdentityStyle.OK_ON_SEL : IdentityStyle.OK;
                } else {
                    dColor = isSel ? IdentityStyle.SEL_MUTED : IdentityStyle.DIM;
                }
                IdentityStyle.drawDiamond(slot.clip.graphics, 20, ROW_H * 0.5, 5, dColor, dFilled);

                // Subtle Starfield right chevron affordance on selected row
                if (isSel) {
                    var cx:Number = CONTENT_W - 18;
                    var cy:Number = ROW_H * 0.5;
                    slot.clip.graphics.lineStyle(2, IdentityStyle.SEL_TEXT, 0.8);
                    slot.clip.graphics.moveTo(cx - 4, cy - 6);
                    slot.clip.graphics.lineTo(cx + 2, cy);
                    slot.clip.graphics.lineTo(cx - 4, cy + 6);
                    slot.clip.graphics.lineStyle();
                }

                IdentityStyle.setColor(slot.title, isSel ? IdentityStyle.SEL_TEXT : IdentityStyle.TEXT);
                IdentityStyle.setColor(slot.sub, IdentityStyle.statusColor(int(data.subtitleKind), isSel));
                IdentityStyle.setColor(slot.tag, IdentityStyle.statusColor(int(data.rightTagKind), isSel));
                IdentityStyle.fit(slot.title, String(data.title || ""));
                IdentityStyle.fit(slot.sub, String(data.subtitle || ""));
                IdentityStyle.fit(slot.tag, String(data.rightTag || "").toUpperCase());
                IdentityStyle.centerLabel(slot.tag, ROW_H);
            }

            // Sleek Starfield scrollbar
            var trackH:Number = FOOTER_Y - LIST_TOP - 16;
            scrollTrack.visible = total > VISIBLE_ROWS;
            scrollThumb.visible = total > VISIBLE_ROWS;
            scrollThumb.graphics.clear();
            if (total > VISIBLE_ROWS) {
                var thumbH:Number = Math.max(44, trackH * (VISIBLE_ROWS / Number(total)));
                var maxOff:Number = total - VISIBLE_ROWS;
                scrollThumb.y = LIST_TOP + (trackH - thumbH) * (offset / maxOff);
                fillRect(scrollThumb, 0, 0, 6, thumbH, IdentityStyle.SCROLL_THUMB, 1);
            }
        }

        private function renderDetail():void
        {
            backRow.graphics.clear();
            fillRect(backRow, 0, 0, 220, 30, 0x000000, 0.001);
            // Small left chevron
            backRow.graphics.lineStyle(2, IdentityStyle.MUTED, 0.9);
            backRow.graphics.moveTo(8, 9);
            backRow.graphics.lineTo(2, 15);
            backRow.graphics.lineTo(8, 21);
            backRow.graphics.lineStyle();
            IdentityStyle.setText(backRowLabel, String(state.backLabel || "BACK").toUpperCase());

            IdentityStyle.fit(detailTitle, String(state.detailTitle || ""));
            var subKind:int = int(state.detailSubtitleKind);
            var subCol:uint = IdentityStyle.statusColor(subKind, false);
            detailStatusMark.graphics.clear();
            IdentityStyle.drawDiamond(detailStatusMark.graphics, 7, 9, 5, subCol, subKind == 1 || subKind == 2 || subKind == 3);
            IdentityStyle.setColor(detailSubtitle, subCol);
            IdentityStyle.fit(detailSubtitle, String(state.detailSubtitle || "").toUpperCase());

            var cursorY:int = 258;
            var att:String = String(state.attentionBanner || "");
            attentionBox.visible = att.length > 0;
            if (attentionBox.visible) {
                attentionBox.y = cursorY;
                IdentityStyle.fit(attentionText, att, 52);
                var attH:int = Math.max(46, Math.min(72, Math.ceil(attentionText.textHeight) + 20));
                attentionText.y = Math.round((attH - attentionText.textHeight) / 2) - 2;
                attentionBox.graphics.clear();
                fillRect(attentionBox, 0, 0, CONTENT_W, attH, 0x241D13, 0.95);
                fillRect(attentionBox, 0, 0, 4, attH, IdentityStyle.WARN, 1);
                strokeRect(attentionBox, 0, 0, CONTENT_W, attH, IdentityStyle.WARN, 1, 0.55);
                IdentityStyle.drawDiamond(attentionBox.graphics, 13, attH * 0.5, 4, IdentityStyle.WARN, true);
                cursorY += attH + 12;
            }

            var fb:String = String(state.feedbackBanner || "");
            feedbackText.visible = fb.length > 0;
            if (feedbackText.visible) {
                feedbackText.y = cursorY;
                IdentityStyle.setColor(feedbackText, state.feedbackError ? IdentityStyle.ERR : IdentityStyle.OK);
                IdentityStyle.fit(feedbackText, fb);
                cursorY += 28;
            }

            var choices:Array = state.choices as Array;
            var hasChoices:Boolean = choices && choices.length > 0;
            choicesHeaderRow.visible = hasChoices;
            if (hasChoices) {
                choicesHeaderRow.y = cursorY + 4;
                var hStr:String = String(state.choicesHeading || "").toUpperCase();
                IdentityStyle.setText(choicesHeading, hStr);
                choicesHeaderRow.graphics.clear();
                var hRuleX:Number = Math.min(CONTENT_W - 20, choicesHeading.textWidth + 14);
                var hRuleY:Number = Math.round(choicesHeading.textHeight * 0.5) + 2;
                choicesHeaderRow.graphics.lineStyle(1, IdentityStyle.BORDER, 1);
                choicesHeaderRow.graphics.moveTo(hRuleX, hRuleY);
                choicesHeaderRow.graphics.lineTo(CONTENT_W, hRuleY);
                choicesHeaderRow.graphics.lineStyle();
                cursorY += 30;
            }

            var showTech:Boolean = Boolean(state.showTechnical);
            var maxVisible:int = showTech ? 4 : VISIBLE_CHOICES;
            for (var i:int = 0; i < VISIBLE_CHOICES; ++i) {
                var slot:Object = choiceSlots[i];
                if (!hasChoices || i >= choices.length || i >= maxVisible) {
                    slot.clip.visible = false;
                    slot.dataIndex = -1;
                    continue;
                }
                var c:Object = choices[i];
                slot.clip.visible = true;
                slot.clip.y = cursorY;
                slot.dataIndex = int(c.index);
                cursorY += CHOICE_H + CHOICE_GAP;

                var isSel:Boolean = Boolean(c.selected);
                var isHov:Boolean = (hoveredChoice == i);
                var isAct:Boolean = Boolean(c.active);
                var isEn:Boolean = Boolean(c.enabled);
                var isTechRow:Boolean = Boolean(c.isTechnical);

                slot.clip.graphics.clear();
                var bg:uint;
                var bgAlpha:Number = 1;
                if (isSel) {
                    bg = isEn ? IdentityStyle.SEL_FILL : IdentityStyle.SEL_DISABLED_FILL;
                } else if (isHov && isEn) {
                    bg = IdentityStyle.ROW_HOVER;
                    bgAlpha = 0.96;
                } else if (!isEn) {
                    bg = IdentityStyle.ROW_DISABLED;
                    bgAlpha = 0.85;
                } else if (isTechRow) {
                    bg = IdentityStyle.TBL_KEY_BG;
                    bgAlpha = 0.90;
                } else {
                    bg = IdentityStyle.ROW_BG;
                    bgAlpha = 0.90;
                }
                fillRect(slot.clip, 0, 0, CONTENT_W, CHOICE_H, bg, bgAlpha);

                if (isSel) {
                    fillRect(slot.clip, 0, 0, 4, CHOICE_H, isAct ? IdentityStyle.OK_ON_SEL : IdentityStyle.ORNAMENT_GOLD, 1);
                } else if (isAct) {
                    fillRect(slot.clip, 0, 0, 4, CHOICE_H, isTechRow ? IdentityStyle.INFO : IdentityStyle.OK, 1);
                } else if (isTechRow) {
                    strokeRect(slot.clip, 0, 0, CONTENT_W, CHOICE_H, IdentityStyle.BORDER, 1);
                }

                // Left status mark: + / - for Technical details row, diamond for options
                var cy:Number = CHOICE_H * 0.5;
                if (isTechRow) {
                    var signCol:uint = isSel ? IdentityStyle.SEL_TEXT : IdentityStyle.INFO;
                    slot.clip.graphics.lineStyle(2, signCol, 1);
                    slot.clip.graphics.moveTo(14, cy);
                    slot.clip.graphics.lineTo(24, cy);
                    if (!showTech) {
                        slot.clip.graphics.moveTo(19, cy - 5);
                        slot.clip.graphics.lineTo(19, cy + 5);
                    }
                    slot.clip.graphics.lineStyle();
                } else {
                    var markCol:uint = isAct
                        ? (isSel ? IdentityStyle.OK_ON_SEL : IdentityStyle.OK)
                        : (!isEn ? (isSel ? IdentityStyle.WARN_ON_SEL : IdentityStyle.WARN)
                                 : (isSel ? IdentityStyle.SEL_MUTED : IdentityStyle.DIM));
                    IdentityStyle.drawDiamond(slot.clip.graphics, 19, cy, 4.5, markCol, isAct || !isEn);
                }

                var titleCol:uint = isSel
                    ? (isEn ? IdentityStyle.SEL_TEXT : IdentityStyle.SEL_MUTED)
                    : (isEn ? IdentityStyle.TEXT : IdentityStyle.MUTED);
                var subCol2:uint = isSel ? IdentityStyle.SEL_MUTED : IdentityStyle.MUTED;
                var tagCol:uint = IdentityStyle.statusColor(int(c.kind), isSel);

                IdentityStyle.setColor(slot.label, titleCol);
                IdentityStyle.setColor(slot.sub, subCol2);
                IdentityStyle.setColor(slot.tag, tagCol);
                IdentityStyle.fit(slot.label, String(c.label || ""));
                var subStr:String = String(c.sublabel || "");
                slot.sub.visible = subStr.length > 0;
                if (slot.sub.visible) {
                    slot.label.y = 7;
                    IdentityStyle.fit(slot.sub, subStr);
                } else {
                    IdentityStyle.centerLabel(slot.label, CHOICE_H);
                }
                IdentityStyle.fit(slot.tag, String(c.rightTag || "").toUpperCase());
                IdentityStyle.centerLabel(slot.tag, CHOICE_H);
            }

            // Starfield Database-style Technical details table directly beneath choices
            var hasTech:Boolean = Boolean(state.hasTechnical);
            var tRows:Array = state.technicalRows as Array;
            techPanel.visible = hasTech && showTech && tRows && tRows.length > 0;
            if (techPanel.visible) {
                var maxTableY:int = FOOTER_Y - 14;
                var startY:int = cursorY + 10;
                var availH:int = Math.max(60, maxTableY - startY);
                var maxRowsFit:int = Math.min(techRows.length, Math.min(tRows.length, Math.floor((availH - 12) / (TECH_ROW_H + TECH_ROW_GAP))));
                var panelH:int = 12 + maxRowsFit * (TECH_ROW_H + TECH_ROW_GAP) - TECH_ROW_GAP;
                techPanel.y = startY;
                techPanel.graphics.clear();
                fillRect(techPanel, 0, 0, CONTENT_W, panelH, IdentityStyle.PANEL_DARK, 0.96);
                strokeRect(techPanel, 0, 0, CONTENT_W, panelH, IdentityStyle.BORDER, 1);

                for (var ti:int = 0; ti < techRows.length; ++ti) {
                    var tr:Object = techRows[ti];
                    if (ti < maxRowsFit) {
                        var ry:int = 6 + ti * (TECH_ROW_H + TECH_ROW_GAP);
                        fillRect(techPanel, 6, ry, TECH_KEY_W - 6, TECH_ROW_H, IdentityStyle.TBL_KEY_BG, 1);
                        fillRect(techPanel, TECH_KEY_W + 2, ry, CONTENT_W - TECH_KEY_W - 8, TECH_ROW_H, IdentityStyle.PANEL_DARK, 1);
                        tr.label.visible = true;
                        tr.value.visible = true;
                        tr.label.y = ry + Math.round((TECH_ROW_H - IdentityStyle.SMALL_SIZE) * 0.5) - 3;
                        tr.value.y = tr.label.y;
                        IdentityStyle.fit(tr.label, String(tRows[ti].label || "").toUpperCase());
                        IdentityStyle.fit(tr.value, String(tRows[ti].value || ""));
                    } else {
                        tr.label.visible = false;
                        tr.value.visible = false;
                    }
                }
            }
        }

        private function renderStageOverlay():void
        {
            var hasNpc:Boolean = Boolean(state.previewHasNpc);
            var pState:int = int(state.previewState);
            var npcName:String = String(state.previewNpcName || "");
            var lookName:String = String(state.previewLookName || "");
            var avmPending:Boolean = Boolean(state.previewAvmPending);

            stageCaptionBg.visible = hasNpc && npcName.length > 0;
            if (stageCaptionBg.visible) {
                IdentityStyle.fit(stageCaptionTitle, npcName.toUpperCase());
                var subLine:String = avmPending ? (lookName + "  \u00B7  Makeup finishes on close") : lookName;
                IdentityStyle.fit(stageCaptionSub, subLine);
            }

            if (CONFIG::previewMode) {
                stageStatusText.visible = false;
                return;
            }

            if (!hasNpc) {
                stageStatusText.visible = true;
                IdentityStyle.setText(stageStatusText, "SELECT A PERSON TO PREVIEW");
            } else if (pState == 0) {
                stageStatusText.visible = true;
                IdentityStyle.setText(stageStatusText, "3D PREVIEW AVAILABLE ONCE A SAVE IS LOADED");
            } else if (pState == 2) {
                stageStatusText.visible = true;
                IdentityStyle.setText(stageStatusText, "LOADING 3D PREVIEW...");
            } else if (pState == 4) {
                stageStatusText.visible = true;
                IdentityStyle.setText(stageStatusText, "3D PREVIEW UNAVAILABLE FOR THIS CHARACTER");
            } else {
                stageStatusText.visible = false;
            }
        }

        // Viewport 3D orbit/zoom handlers
        private function onViewportMouseDown(e:MouseEvent):void
        {
            if (!stage) return;
            dragging = true;
            lastDrag = globalToLocal(new Point(e.stageX, e.stageY));
            dragStage = stage;
            dragStage.addEventListener(MouseEvent.MOUSE_MOVE, onViewportMouseMove, true);
            dragStage.addEventListener(MouseEvent.MOUSE_UP, onViewportMouseUp, true);
        }

        private function onViewportMouseMove(e:MouseEvent):void
        {
            if (!dragging) return;
            var pt:Point = globalToLocal(new Point(e.stageX, e.stageY));
            var dx:Number = (pt.x - lastDrag.x) * 0.009;
            var dy:Number = (lastDrag.y - pt.y) * 0.004;
            lastDrag = pt;
            if (code && code.orbit) {
                code.orbit(dx, dy, 0);
            }
        }

        private function onViewportMouseUp(e:MouseEvent):void { endDrag(); }

        private function endDrag():void
        {
            dragging = false;
            if (dragStage) {
                dragStage.removeEventListener(MouseEvent.MOUSE_MOVE, onViewportMouseMove, true);
                dragStage.removeEventListener(MouseEvent.MOUSE_UP, onViewportMouseUp, true);
                dragStage = null;
            }
        }

        private function onViewportWheel(e:MouseEvent):void
        {
            if (code && code.orbit && e.delta != 0) {
                code.orbit(0, 0, e.delta > 0 ? 0.16 : -0.16);
            }
        }

        // Sidebar mouse handlers
        private function onTabClick(e:MouseEvent):void
        {
            dispatch("tab", e.currentTarget.name);
        }

        private function onToggleTabClick(e:MouseEvent):void
        {
            dispatch("toggleTab", "");
        }

        private function onClearPackFilterClick(e:MouseEvent):void
        {
            dispatch("clearPackFilter", "");
        }

        private function onSidebarWheel(e:MouseEvent):void
        {
            if (e.delta != 0) {
                dispatch("scroll", e.delta > 0 ? "-2" : "2");
            }
        }

        private function onListRowOver(e:MouseEvent):void
        {
            var idx:int = int(e.currentTarget.name);
            hoveredRow = idx;
            if (idx >= 0 && idx < listSlots.length && !listSlots[idx].isHeader && listSlots[idx].itemIndex >= 0) {
                dispatch("hoverRow", String(listSlots[idx].itemIndex));
            }
        }

        private function onListRowOut(e:MouseEvent):void
        {
            hoveredRow = -1;
            if (state) render();
        }

        private function onListRowClick(e:MouseEvent):void
        {
            var idx:int = int(e.currentTarget.name);
            if (idx >= 0 && idx < listSlots.length && !listSlots[idx].isHeader && listSlots[idx].itemIndex >= 0) {
                dispatch("openRow", String(listSlots[idx].itemIndex));
            }
        }

        private function onDetailBackClick(e:MouseEvent):void
        {
            dispatch("back", "");
        }

        private function onChoiceOver(e:MouseEvent):void
        {
            hoveredChoice = int(e.currentTarget.name);
            if (state) render();
        }

        private function onChoiceOut(e:MouseEvent):void
        {
            hoveredChoice = -1;
            if (state) render();
        }

        private function onChoiceClick(e:MouseEvent):void
        {
            var idx:int = int(e.currentTarget.name);
            if (idx >= 0 && idx < choiceSlots.length && choiceSlots[idx].dataIndex >= 0) {
                dispatch("clickChoice", String(choiceSlots[idx].dataIndex));
            }
        }

        private function onContextPromptClick(e:MouseEvent):void
        {
            if (state && int(state.mode) == 1) {
                dispatch("toggleTechnical", "");
            } else {
                dispatch("toggleTab", "");
            }
        }

        private function onCloseClick(e:MouseEvent):void
        {
            if (state && int(state.mode) == 1) {
                dispatch("back", "");
            } else {
                closeMenu();
            }
        }
    }
}
