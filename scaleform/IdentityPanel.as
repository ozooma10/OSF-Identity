package
{
    import flash.display.Sprite;
    import flash.display.Stage;
    import flash.events.MouseEvent;
    import flash.geom.Point;
    import flash.text.TextField;

    public final class IdentityPanel extends Sprite
    {
        private static const SIDEBAR_W:int = 692;
        private static const TOP_H:int = 84;
        private static const FOOTER_Y:int = 1020;
        private static const VISIBLE_ROWS:int = 12;
        private static const ROW_H:int = 72;
        private static const ROW_GAP:int = 2;
        private static const LIST_TOP:int = 98;
        private static const VISIBLE_CHOICES:int = 6;
        private static const CHOICE_H:int = 64;
        private static const CHOICE_GAP:int = 6;

        private var code:Object;
        private var onClose:Function;
        private var state:Object;
        private var gamepad:Boolean = false;
        private var firstPoll:Boolean = true;
        private var searchActive:Boolean = false;
        private var searchBuffer:String = "";
        private var hoveredRow:int = -1;
        private var hoveredChoice:int = -1;

        // 3D viewport drag state
        private var viewport:Sprite;
        private var dragging:Boolean = false;
        private var dragStage:Stage;
        private var lastDrag:Point;

        // Left sidebar layers
        private var sidebarLayer:Sprite;
        private var tabButtons:Array = [];
        private var searchToggleBtn:Sprite;
        private var searchToggleLabel:TextField;
        private var searchInputBar:Sprite;
        private var searchInputText:TextField;
        private var searchClearBtn:Sprite;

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
        private var detailSubtitle:TextField;
        private var attentionBox:Sprite;
        private var attentionText:TextField;
        private var feedbackText:TextField;
        private var choicesHeading:TextField;
        private var choiceSlots:Array = [];
        private var techToggleBtn:Sprite;
        private var techToggleLabel:TextField;
        private var techPanel:Sprite;
        private var techRows:Array = [];

        // Minimal footer
        private var closeBtn:Sprite;
        private var closeKeyCap:Sprite;
        private var closeKeyLabel:TextField;
        private var closeTextLabel:TextField;
        private var footerHint:TextField;

        // Calm right-stage overlay (only subtle caption + loading/unavailable notice)
        private var stageOverlay:Sprite;
        private var stageStatusText:TextField;
        private var stageCaptionBg:Sprite;
        private var stageCaptionTitle:TextField;
        private var stageCaptionSub:TextField;
        private var stageControlHint:TextField;

        public function IdentityPanel(nativeCode:Object, closeFn:Function)
        {
            code = nativeCode;
            onClose = closeFn;
            buildStageViewport();
            buildSidebarChrome();
            buildTopBar();
            buildListView();
            buildDetailView();
            buildStageOverlay();
            buildFooter();
        }

        public function isSearchActive():Boolean { return searchActive; }

        public function setSearchActive(active:Boolean):void
        {
            if (searchActive == active) return;
            searchActive = active;
            paintSearchUI();
        }

        public function handleSearchKey(keyCode:uint, charCode:uint):void
        {
            if (keyCode == 27 || keyCode == 13) {
                searchActive = false;
                paintSearchUI();
                return;
            }
            if (keyCode == 8) {
                if (searchBuffer.length > 0) {
                    searchBuffer = searchBuffer.substr(0, searchBuffer.length - 1);
                    dispatch("search", searchBuffer);
                }
                paintSearchUI();
                return;
            }
            if (charCode >= 32 && charCode <= 126 && searchBuffer.length < 40) {
                searchBuffer += String.fromCharCode(charCode);
                dispatch("search", searchBuffer);
                paintSearchUI();
            }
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
                paintFooterHints();
            }
            if (res.changed) {
                state = res;
                searchBuffer = res.search ? String(res.search) : "";
                render();
            }
        }

        public function userEvent(name:String, pressed:Boolean):Boolean
        {
            if (searchActive) {
                if (name == "Cancel" && !pressed) {
                    searchActive = false;
                    paintSearchUI();
                    return true;
                }
                return true;
            }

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
            searchActive = false;
        }

        private function closeMenu():void
        {
            endDrag();
            searchActive = false;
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

        private function buildStageViewport():void
        {
            viewport = new Sprite();
            viewport.x = SIDEBAR_W;
            viewport.y = 0;
            // Transparent interactive hit area over the 3D MenuPaperDoll studio scene.
            // In offline Ruffle previewMode, draw a calm mock studio backdrop matching the inspo.
            if (CONFIG::previewMode) {
                fillRect(viewport, 0, 0, 1920 - SIDEBAR_W, 1080, 0x2F3941, 1);
                fillRect(viewport, 0, 0, 1920 - SIDEBAR_W, 56, 0x262E35, 1);
                fillRect(viewport, 0, 620, 1920 - SIDEBAR_W, 460, 0x232B31, 1);
                // Three subtle architectural background panes
                fillRect(viewport, 66, 104, 340, 504, 0x677580, 0.55);
                fillRect(viewport, 446, 104, 340, 504, 0x677580, 0.55);
                fillRect(viewport, 826, 104, 340, 504, 0x677580, 0.55);
                // Soft centered placeholder portrait bust
                viewport.graphics.beginFill(0x3D434B);
                viewport.graphics.drawRoundRect(410, 520, 410, 560, 140, 140);
                viewport.graphics.endFill();
                viewport.graphics.beginFill(0xB3B7BE);
                viewport.graphics.drawEllipse(510, 224, 210, 260);
                viewport.graphics.endFill();
                viewport.graphics.beginFill(0x9A9FA7);
                viewport.graphics.drawEllipse(498, 176, 234, 152);
                viewport.graphics.endFill();
            } else {
                fillRect(viewport, 0, 0, 1920 - SIDEBAR_W + 4096, 1080, 0x000000, 0.001);
            }
            viewport.addEventListener(MouseEvent.MOUSE_DOWN, onViewportMouseDown);
            viewport.addEventListener(MouseEvent.MOUSE_WHEEL, onViewportWheel);
            addChild(viewport);
        }

        private function buildSidebarChrome():void
        {
            sidebarLayer = new Sprite();
            addChild(sidebarLayer);
            // Oversized left backdrop handles ultrawide ShowAll margins cleanly.
            fillRect(sidebarLayer, -4096, -4096, SIDEBAR_W + 4096, 9272, IdentityStyle.SIDEBAR_BG, 0.98);
            fillRect(sidebarLayer, SIDEBAR_W - 1, 0, 1, 1080, IdentityStyle.BORDER, 1);
            fillRect(sidebarLayer, 0, TOP_H, SIDEBAR_W, 1, IdentityStyle.BORDER, 1);
            fillRect(sidebarLayer, 0, FOOTER_Y, SIDEBAR_W, 1, IdentityStyle.BORDER, 1);
        }

        private function buildTopBar():void
        {
            var names:Array = ["People", "Packs"];
            var xs:Array = [16, 142];
            var ws:Array = [112, 104];
            for (var i:int = 0; i < 2; ++i) {
                var btn:Sprite = new Sprite();
                btn.x = xs[i];
                btn.y = 12;
                btn.name = String(i);
                btn.buttonMode = true;
                btn.mouseChildren = false;
                btn.addEventListener(MouseEvent.CLICK, onTabClick);
                sidebarLayer.addChild(btn);
                var lbl:TextField = IdentityStyle.field(names[i], 0, 18, ws[i], 36, IdentityStyle.TAB_SIZE, IdentityStyle.TEXT);
                IdentityStyle.align(lbl, "center");
                btn.addChild(lbl);
                tabButtons.push({ clip: btn, label: lbl, width: ws[i] });
            }

            // Quiet search trigger on the far right of the top bar
            searchToggleBtn = new Sprite();
            searchToggleBtn.x = 566;
            searchToggleBtn.y = 24;
            searchToggleBtn.buttonMode = true;
            searchToggleBtn.mouseChildren = false;
            searchToggleBtn.addEventListener(MouseEvent.CLICK, onSearchToggleClick);
            sidebarLayer.addChild(searchToggleBtn);
            searchToggleLabel = IdentityStyle.field("Search", 0, 7, 104, 28, IdentityStyle.SUB_SIZE, IdentityStyle.MUTED);
            IdentityStyle.align(searchToggleLabel, "center");
            searchToggleBtn.addChild(searchToggleLabel);

            // Inline search bar (hidden unless active or non-empty)
            searchInputBar = new Sprite();
            searchInputBar.x = 274;
            searchInputBar.y = 22;
            searchInputBar.visible = false;
            sidebarLayer.addChild(searchInputBar);
            searchInputText = IdentityStyle.field("", 12, 8, 326, 26, IdentityStyle.SUB_SIZE, IdentityStyle.TEXT);
            searchInputBar.addChild(searchInputText);

            searchClearBtn = new Sprite();
            searchClearBtn.x = 342;
            searchClearBtn.y = 4;
            searchClearBtn.buttonMode = true;
            searchClearBtn.mouseChildren = false;
            searchClearBtn.addEventListener(MouseEvent.CLICK, onSearchClearClick);
            var clearLbl:TextField = IdentityStyle.field("x", 0, 4, 48, 26, IdentityStyle.SUB_SIZE, IdentityStyle.MUTED);
            IdentityStyle.align(clearLbl, "center");
            searchClearBtn.addChild(clearLbl);
            searchInputBar.addChild(searchClearBtn);
            paintSearchUI();
        }

        private function buildListView():void
        {
            listView = new Sprite();
            sidebarLayer.addChild(listView);
            listView.addEventListener(MouseEvent.MOUSE_WHEEL, onSidebarWheel);

            // Subtle filter chip shown only when inspecting a specific pack's people
            packFilterChip = new Sprite();
            packFilterChip.x = 20;
            packFilterChip.y = 94;
            packFilterChip.buttonMode = true;
            packFilterChip.mouseChildren = false;
            packFilterChip.visible = false;
            packFilterChip.addEventListener(MouseEvent.CLICK, onClearPackFilterClick);
            listView.addChild(packFilterChip);
            packFilterLabel = IdentityStyle.field("", 12, 6, 620, 26, IdentityStyle.SUB_SIZE, IdentityStyle.INFO);
            packFilterChip.addChild(packFilterLabel);

            for (var i:int = 0; i < VISIBLE_ROWS; ++i) {
                var slot:Sprite = new Sprite();
                slot.x = 0;
                slot.y = LIST_TOP + i * (ROW_H + ROW_GAP);
                slot.name = String(i);
                slot.mouseChildren = false;
                slot.addEventListener(MouseEvent.CLICK, onListRowClick);
                slot.addEventListener(MouseEvent.ROLL_OVER, onListRowOver);
                slot.addEventListener(MouseEvent.ROLL_OUT, onListRowOut);
                listView.addChild(slot);

                var headerLbl:TextField = IdentityStyle.field("", 22, 34, 620, 26, IdentityStyle.SECTION_SIZE, IdentityStyle.MUTED);
                var titleLbl:TextField = IdentityStyle.field("", 86, 12, 434, 28, IdentityStyle.ROW_TITLE_SIZE, IdentityStyle.TEXT);
                var subLbl:TextField = IdentityStyle.field("", 86, 40, 434, 24, IdentityStyle.SUB_SIZE, IdentityStyle.MUTED);
                var tagLbl:TextField = IdentityStyle.field("", 528, 22, 132, 26, IdentityStyle.SUB_SIZE, IdentityStyle.INFO);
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

            listEmptyTitle = IdentityStyle.field("", 36, 360, SIDEBAR_W - 72, 36, IdentityStyle.ROW_TITLE_SIZE, IdentityStyle.TEXT);
            IdentityStyle.align(listEmptyTitle, "center");
            listEmptyTitle.visible = false;
            listView.addChild(listEmptyTitle);

            listEmptySub = IdentityStyle.field("", 36, 402, SIDEBAR_W - 72, 80, IdentityStyle.BODY_SIZE, IdentityStyle.MUTED, true);
            IdentityStyle.align(listEmptySub, "center");
            listEmptySub.visible = false;
            listView.addChild(listEmptySub);

            scrollTrack = new Sprite();
            scrollTrack.x = SIDEBAR_W - 14;
            scrollTrack.y = TOP_H + 10;
            fillRect(scrollTrack, 0, 0, 8, FOOTER_Y - TOP_H - 20, IdentityStyle.SCROLL_TRACK, 1);
            listView.addChild(scrollTrack);

            scrollThumb = new Sprite();
            scrollThumb.x = SIDEBAR_W - 14;
            scrollThumb.y = TOP_H + 10;
            listView.addChild(scrollThumb);
        }

        private function buildDetailView():void
        {
            detailView = new Sprite();
            detailView.visible = false;
            detailView.addEventListener(MouseEvent.MOUSE_WHEEL, onSidebarWheel);
            sidebarLayer.addChild(detailView);

            backRow = new Sprite();
            backRow.x = 16;
            backRow.y = 98;
            backRow.buttonMode = true;
            backRow.mouseChildren = false;
            backRow.addEventListener(MouseEvent.CLICK, onDetailBackClick);
            detailView.addChild(backRow);
            backRowLabel = IdentityStyle.field("<  People", 10, 7, 260, 28, IdentityStyle.BODY_SIZE, IdentityStyle.MUTED);
            backRow.addChild(backRowLabel);

            detailTitle = IdentityStyle.field("", 24, 146, SIDEBAR_W - 48, 42, IdentityStyle.DETAIL_TITLE_SIZE, IdentityStyle.TEXT);
            detailView.addChild(detailTitle);

            detailSubtitle = IdentityStyle.field("", 24, 188, SIDEBAR_W - 48, 26, IdentityStyle.BODY_SIZE, IdentityStyle.MUTED);
            detailView.addChild(detailSubtitle);

            attentionBox = new Sprite();
            attentionBox.x = 24;
            attentionBox.y = 224;
            attentionBox.visible = false;
            detailView.addChild(attentionBox);
            attentionText = IdentityStyle.field("", 14, 10, SIDEBAR_W - 76, 54, IdentityStyle.SUB_SIZE, IdentityStyle.WARN, true);
            attentionBox.addChild(attentionText);

            feedbackText = IdentityStyle.field("", 24, 224, SIDEBAR_W - 48, 26, IdentityStyle.SUB_SIZE, IdentityStyle.OK);
            feedbackText.visible = false;
            detailView.addChild(feedbackText);

            choicesHeading = IdentityStyle.field("", 24, 268, SIDEBAR_W - 48, 22, IdentityStyle.SMALL_SIZE, IdentityStyle.MUTED);
            detailView.addChild(choicesHeading);

            for (var c:int = 0; c < VISIBLE_CHOICES; ++c) {
                var cRow:Sprite = new Sprite();
                cRow.x = 24;
                cRow.y = 296 + c * (CHOICE_H + CHOICE_GAP);
                cRow.name = String(c);
                cRow.buttonMode = true;
                cRow.mouseChildren = false;
                cRow.addEventListener(MouseEvent.CLICK, onChoiceClick);
                cRow.addEventListener(MouseEvent.ROLL_OVER, onChoiceOver);
                cRow.addEventListener(MouseEvent.ROLL_OUT, onChoiceOut);
                detailView.addChild(cRow);

                var cLbl:TextField = IdentityStyle.field("", 18, 7, 480, 30, IdentityStyle.ROW_TITLE_SIZE, IdentityStyle.TEXT);
                var cSub:TextField = IdentityStyle.field("", 18, CONFIG::largeText ? 36 : 35, 480, 24, IdentityStyle.SMALL_SIZE, IdentityStyle.MUTED);
                var cTag:TextField = IdentityStyle.field("", 506, 19, 122, 26, IdentityStyle.SUB_SIZE, IdentityStyle.OK);
                IdentityStyle.align(cTag, "right");
                cRow.addChild(cLbl);
                cRow.addChild(cSub);
                cRow.addChild(cTag);
                cRow.visible = false;

                choiceSlots.push({ clip: cRow, label: cLbl, sub: cSub, tag: cTag, dataIndex: -1 });
            }

            // Collapsible Technical details toggle (collapsed by default)
            techToggleBtn = new Sprite();
            techToggleBtn.x = 24;
            techToggleBtn.y = 720;
            techToggleBtn.buttonMode = true;
            techToggleBtn.mouseChildren = false;
            techToggleBtn.addEventListener(MouseEvent.CLICK, onTechToggleClick);
            detailView.addChild(techToggleBtn);
            techToggleLabel = IdentityStyle.field("+  Technical details", 12, 8, SIDEBAR_W - 72, 26, IdentityStyle.SUB_SIZE, IdentityStyle.MUTED);
            techToggleBtn.addChild(techToggleLabel);

            techPanel = new Sprite();
            techPanel.x = 24;
            techPanel.y = 762;
            techPanel.visible = false;
            detailView.addChild(techPanel);
            for (var t:int = 0; t < 8; ++t) {
                var tLbl:TextField = IdentityStyle.field("", 12, 10 + t * 28, 148, 24, IdentityStyle.SMALL_SIZE, IdentityStyle.DIM);
                var tVal:TextField = IdentityStyle.field("", 164, 10 + t * 28, SIDEBAR_W - 224, 24, IdentityStyle.SMALL_SIZE, IdentityStyle.MUTED);
                techPanel.addChild(tLbl);
                techPanel.addChild(tVal);
                techRows.push({ label: tLbl, value: tVal });
            }
        }

        private function buildFooter():void
        {
            closeBtn = new Sprite();
            closeBtn.x = 20;
            closeBtn.y = FOOTER_Y + 12;
            closeBtn.buttonMode = true;
            closeBtn.mouseChildren = false;
            closeBtn.addEventListener(MouseEvent.CLICK, onCloseClick);
            sidebarLayer.addChild(closeBtn);

            closeKeyCap = new Sprite();
            closeKeyCap.x = 0;
            closeKeyCap.y = 4;
            closeBtn.addChild(closeKeyCap);
            closeKeyLabel = IdentityStyle.field("Esc", 0, 4, 48, 24, IdentityStyle.SMALL_SIZE, IdentityStyle.TEXT);
            IdentityStyle.align(closeKeyLabel, "center");
            closeKeyCap.addChild(closeKeyLabel);

            closeTextLabel = IdentityStyle.field("Close", 60, 6, 300, 28, IdentityStyle.BODY_SIZE, IdentityStyle.MUTED);
            closeBtn.addChild(closeTextLabel);

            footerHint = IdentityStyle.field("", 370, FOOTER_Y + 20, SIDEBAR_W - 392, 24, IdentityStyle.SMALL_SIZE, IdentityStyle.DIM);
            IdentityStyle.align(footerHint, "right");
            sidebarLayer.addChild(footerHint);

            paintFooterHints();
        }

        private function buildStageOverlay():void
        {
            stageOverlay = new Sprite();
            stageOverlay.mouseEnabled = false;
            stageOverlay.mouseChildren = false;
            addChild(stageOverlay);

            stageStatusText = IdentityStyle.field("", SIDEBAR_W + 80, 500, 1920 - SIDEBAR_W - 160, 60, IdentityStyle.BODY_SIZE, IdentityStyle.MUTED, true);
            IdentityStyle.align(stageStatusText, "center");
            stageStatusText.visible = false;
            stageOverlay.addChild(stageStatusText);

            stageCaptionBg = new Sprite();
            stageCaptionBg.x = 1920 - 460;
            stageCaptionBg.y = 958;
            stageCaptionBg.visible = false;
            stageOverlay.addChild(stageCaptionBg);
            fillRect(stageCaptionBg, 0, 0, 424, 92, IdentityStyle.SIDEBAR_BG, 0.74);
            strokeRect(stageCaptionBg, 0, 0, 424, 92, IdentityStyle.BORDER, 1, 0.8);

            stageCaptionTitle = IdentityStyle.field("", 16, 10, 392, 30, IdentityStyle.ROW_TITLE_SIZE, IdentityStyle.TEXT);
            IdentityStyle.align(stageCaptionTitle, "right");
            stageCaptionSub = IdentityStyle.field("", 16, CONFIG::largeText ? 40 : 39, 392, 24, IdentityStyle.SUB_SIZE, IdentityStyle.MUTED);
            IdentityStyle.align(stageCaptionSub, "right");
            stageControlHint = IdentityStyle.field("Drag to turn  \u00B7  Scroll to zoom", 16, CONFIG::largeText ? 65 : 63, 392, 22, IdentityStyle.SMALL_SIZE, IdentityStyle.DIM);
            IdentityStyle.align(stageControlHint, "right");
            stageCaptionBg.addChild(stageCaptionTitle);
            stageCaptionBg.addChild(stageCaptionSub);
            stageCaptionBg.addChild(stageControlHint);
        }

        private function paintSearchUI():void
        {
            var showBar:Boolean = searchActive || searchBuffer.length > 0;
            searchToggleBtn.visible = !showBar;
            searchInputBar.visible = showBar;

            searchToggleBtn.graphics.clear();
            fillRect(searchToggleBtn, 0, 0, 104, 34, IdentityStyle.CARD_BG, 1);
            strokeRect(searchToggleBtn, 0, 0, 104, 34, IdentityStyle.BORDER, 1);
            IdentityStyle.centerLabel(searchToggleLabel, 34);

            if (showBar) {
                searchInputBar.graphics.clear();
                fillRect(searchInputBar, 0, 0, 396, 38, IdentityStyle.CARD_BG, 1);
                strokeRect(searchInputBar, 0, 0, 396, 38, searchActive ? IdentityStyle.INFO : IdentityStyle.BORDER_STRONG, 1);
                if (searchActive) {
                    IdentityStyle.setColor(searchInputText, IdentityStyle.TEXT);
                    IdentityStyle.fit(searchInputText, searchBuffer + "_");
                } else {
                    IdentityStyle.setColor(searchInputText, IdentityStyle.TEXT);
                    IdentityStyle.fit(searchInputText, searchBuffer);
                }
            }
        }

        private function paintFooterHints():void
        {
            var pending:int = state ? int(state.pendingChanges) : 0;
            var inDetail:Boolean = state && int(state.mode) == 1;

            closeKeyCap.graphics.clear();
            var capW:int = gamepad ? 36 : 48;
            closeKeyLabel.width = capW;
            fillRect(closeKeyCap, 0, 0, capW, 28, IdentityStyle.CARD_BG, 1);
            strokeRect(closeKeyCap, 0, 0, capW, 28, IdentityStyle.BORDER_STRONG, 1);
            IdentityStyle.setText(closeKeyLabel, gamepad ? "B" : "Esc");
            IdentityStyle.centerLabel(closeKeyLabel, 28);
            closeTextLabel.x = capW + 14;

            if (inDetail) {
                IdentityStyle.setColor(closeTextLabel, IdentityStyle.TEXT);
                IdentityStyle.setText(closeTextLabel, "Back");
                IdentityStyle.setText(footerHint, gamepad ? "Y: Technical details" : "T: Technical details");
            } else if (pending > 0) {
                IdentityStyle.setColor(closeTextLabel, IdentityStyle.WARN);
                IdentityStyle.setText(closeTextLabel, "Apply & Close (" + pending + ")");
                IdentityStyle.setText(footerHint, gamepad ? "RS: Rotate 3D" : "Changes apply on close");
            } else {
                IdentityStyle.setColor(closeTextLabel, IdentityStyle.MUTED);
                IdentityStyle.setText(closeTextLabel, "Close");
                IdentityStyle.setText(footerHint, gamepad ? "LB/RB: Switch tab" : "/: Search");
            }

            if (stageControlHint) {
                IdentityStyle.setText(stageControlHint, gamepad ? "Right Stick: Turn" : "Drag to turn  \u00B7  Scroll to zoom");
            }
        }

        private function render():void
        {
            if (!state) return;

            var tab:int = int(state.tab);
            var mode:int = int(state.mode);

            // Top underline tabs
            for (var t:int = 0; t < 2; ++t) {
                var tb:Object = tabButtons[t];
                var activeTab:Boolean = (t == tab);
                tb.clip.graphics.clear();
                fillRect(tb.clip, 0, 0, tb.width, TOP_H - 12, 0x000000, 0.001);
                if (activeTab) {
                    fillRect(tb.clip, 10, TOP_H - 15, tb.width - 20, 3, IdentityStyle.TEXT, 1);
                }
                IdentityStyle.setColor(tb.label, activeTab ? IdentityStyle.TEXT : IdentityStyle.MUTED);
            }

            paintSearchUI();
            paintFooterHints();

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
                fillRect(packFilterChip, 0, 0, SIDEBAR_W - 44, 34, IdentityStyle.CARD_BG, 1);
                strokeRect(packFilterChip, 0, 0, SIDEBAR_W - 44, 34, IdentityStyle.INFO, 1);
                IdentityStyle.fit(packFilterLabel, "Showing pack: " + pf + "   (click to clear)");
                listStartY = LIST_TOP + 42;
            }

            var rows:Array = state.rows as Array;
            var total:int = int(state.flatTotal);
            var offset:int = int(state.flatOffset);
            var hasRows:Boolean = rows && rows.length > 0;

            listEmptyTitle.visible = !hasRows;
            listEmptySub.visible = !hasRows;
            if (!hasRows) {
                IdentityStyle.setText(listEmptyTitle, String(state.emptyTitle || ""));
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
                    IdentityStyle.setText(slot.header, String(data.title || ""));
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
                if (isSel) {
                    fillRect(slot.clip, 0, 0, SIDEBAR_W - 18, ROW_H, IdentityStyle.ROW_SELECTED, 1);
                    fillRect(slot.clip, 0, 8, 3, ROW_H - 16, IdentityStyle.TEXT, 1);
                } else if (isHov) {
                    fillRect(slot.clip, 0, 0, SIDEBAR_W - 18, ROW_H, IdentityStyle.ROW_HOVER, 1);
                } else {
                    fillRect(slot.clip, 0, 0, SIDEBAR_W - 18, ROW_H, 0x000000, 0.001);
                }

                IdentityStyle.drawAvatar(slot.clip.graphics, 22, 12, 48, int(data.avatar), int(data.avatarHue));
                IdentityStyle.setColor(slot.title, IdentityStyle.TEXT);
                IdentityStyle.setColor(slot.sub, IdentityStyle.statusColor(int(data.subtitleKind)));
                IdentityStyle.setColor(slot.tag, IdentityStyle.statusColor(int(data.rightTagKind)));
                IdentityStyle.fit(slot.title, String(data.title || ""));
                IdentityStyle.fit(slot.sub, String(data.subtitle || ""));
                IdentityStyle.fit(slot.tag, String(data.rightTag || ""));
            }

            // Sleek scrollbar
            var trackH:Number = FOOTER_Y - TOP_H - 20;
            scrollTrack.visible = total > VISIBLE_ROWS;
            scrollThumb.visible = total > VISIBLE_ROWS;
            scrollThumb.graphics.clear();
            if (total > VISIBLE_ROWS) {
                var thumbH:Number = Math.max(44, trackH * (VISIBLE_ROWS / Number(total)));
                var maxOff:Number = total - VISIBLE_ROWS;
                scrollThumb.y = TOP_H + 10 + (trackH - thumbH) * (offset / maxOff);
                fillRect(scrollThumb, 0, 0, 8, thumbH, IdentityStyle.SCROLL_THUMB, 1);
            }
        }

        private function renderDetail():void
        {
            backRow.graphics.clear();
            fillRect(backRow, 0, 0, 220, 38, IdentityStyle.CARD_BG, 0.001);
            IdentityStyle.setText(backRowLabel, "<   " + String(state.backLabel || "Back"));

            IdentityStyle.fit(detailTitle, String(state.detailTitle || ""));
            IdentityStyle.setColor(detailSubtitle, IdentityStyle.statusColor(int(state.detailSubtitleKind)));
            IdentityStyle.fit(detailSubtitle, String(state.detailSubtitle || ""));

            var cursorY:int = 224;
            var att:String = String(state.attentionBanner || "");
            attentionBox.visible = att.length > 0;
            if (attentionBox.visible) {
                attentionBox.y = cursorY;
                IdentityStyle.fit(attentionText, att, 56);
                var attH:int = Math.max(46, Math.min(78, Math.ceil(attentionText.textHeight) + 22));
                attentionText.y = Math.round((attH - attentionText.textHeight) / 2) - 2;
                attentionBox.graphics.clear();
                fillRect(attentionBox, 0, 0, SIDEBAR_W - 48, attH, 0x261F14, 1);
                strokeRect(attentionBox, 0, 0, SIDEBAR_W - 48, attH, IdentityStyle.WARN, 1, 0.7);
                cursorY += attH + 14;
            }

            var fb:String = String(state.feedbackBanner || "");
            feedbackText.visible = fb.length > 0;
            if (feedbackText.visible) {
                feedbackText.y = cursorY;
                IdentityStyle.setColor(feedbackText, state.feedbackError ? IdentityStyle.ERR : IdentityStyle.OK);
                IdentityStyle.fit(feedbackText, fb);
                cursorY += 32;
            }

            var choices:Array = state.choices as Array;
            var hasChoices:Boolean = choices && choices.length > 0;
            choicesHeading.visible = hasChoices;
            if (hasChoices) {
                choicesHeading.y = cursorY + 4;
                IdentityStyle.setText(choicesHeading, String(state.choicesHeading || ""));
                cursorY += 32;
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

                slot.clip.graphics.clear();
                var bg:uint = isSel ? IdentityStyle.ROW_SELECTED : (isHov && isEn ? IdentityStyle.ROW_HOVER : IdentityStyle.CARD_BG);
                fillRect(slot.clip, 0, 0, SIDEBAR_W - 48, CHOICE_H, bg, isEn ? 1 : 0.45);
                strokeRect(slot.clip, 0, 0, SIDEBAR_W - 48, CHOICE_H, isSel ? IdentityStyle.BORDER_STRONG : IdentityStyle.BORDER, 1);
                if (isAct) {
                    fillRect(slot.clip, 0, 0, 4, CHOICE_H, IdentityStyle.OK, 1);
                } else if (isSel) {
                    fillRect(slot.clip, 0, 0, 3, CHOICE_H, IdentityStyle.TEXT, 1);
                }

                IdentityStyle.setColor(slot.label, isEn ? IdentityStyle.TEXT : IdentityStyle.MUTED);
                IdentityStyle.setColor(slot.sub, IdentityStyle.MUTED);
                IdentityStyle.setColor(slot.tag, IdentityStyle.statusColor(int(c.kind)));
                IdentityStyle.fit(slot.label, String(c.label || ""));
                var subStr:String = String(c.sublabel || "");
                slot.sub.visible = subStr.length > 0;
                if (slot.sub.visible) {
                    slot.label.y = 7;
                    IdentityStyle.fit(slot.sub, subStr);
                } else {
                    IdentityStyle.centerLabel(slot.label, CHOICE_H);
                }
                IdentityStyle.fit(slot.tag, String(c.rightTag || ""));
            }

            // Collapsible Technical details toggle (quiet, tucked beneath choices)
            var hasTech:Boolean = Boolean(state.hasTechnical);
            techToggleBtn.visible = hasTech;
            if (hasTech) {
                techToggleBtn.y = Math.min(cursorY + 14, showTech ? 720 : 962);
                techToggleBtn.graphics.clear();
                fillRect(techToggleBtn, 0, 0, SIDEBAR_W - 48, 38, IdentityStyle.CARD_BG, 0.7);
                strokeRect(techToggleBtn, 0, 0, SIDEBAR_W - 48, 38, IdentityStyle.BORDER, 1);
                IdentityStyle.setText(techToggleLabel, (showTech ? "-   Hide technical details" : "+   Technical details"));
            }

            var tRows:Array = state.technicalRows as Array;
            techPanel.visible = hasTech && showTech && tRows && tRows.length > 0;
            if (techPanel.visible) {
                var panelH:int = Math.min(238, 18 + Math.min(tRows.length, techRows.length) * 28);
                techPanel.y = techToggleBtn.y + 42;
                techPanel.graphics.clear();
                fillRect(techPanel, 0, 0, SIDEBAR_W - 48, panelH, 0x080A0D, 1);
                strokeRect(techPanel, 0, 0, SIDEBAR_W - 48, panelH, IdentityStyle.BORDER, 1);
                for (var ti:int = 0; ti < techRows.length; ++ti) {
                    var tr:Object = techRows[ti];
                    if (ti < tRows.length) {
                        tr.label.visible = true;
                        tr.value.visible = true;
                        IdentityStyle.fit(tr.label, String(tRows[ti].label || ""));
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
                IdentityStyle.fit(stageCaptionTitle, npcName);
                var subLine:String = avmPending ? (lookName + "  ·  Makeup finishes on close") : lookName;
                IdentityStyle.fit(stageCaptionSub, subLine);
            }

            if (CONFIG::previewMode) {
                stageStatusText.visible = false;
                return;
            }

            if (!hasNpc) {
                stageStatusText.visible = true;
                IdentityStyle.setText(stageStatusText, "Select a person to preview");
            } else if (pState == 0) {
                stageStatusText.visible = true;
                IdentityStyle.setText(stageStatusText, "3D preview is available once a save is loaded");
            } else if (pState == 2) {
                stageStatusText.visible = true;
                IdentityStyle.setText(stageStatusText, "Loading 3D preview...");
            } else if (pState == 4) {
                stageStatusText.visible = true;
                IdentityStyle.setText(stageStatusText, "3D preview unavailable for this character");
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
            searchActive = false;
            dispatch("tab", e.currentTarget.name);
        }

        private function onSearchToggleClick(e:MouseEvent):void
        {
            setSearchActive(true);
        }

        private function onSearchClearClick(e:MouseEvent):void
        {
            searchActive = false;
            searchBuffer = "";
            dispatch("search", "");
            paintSearchUI();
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

        private function onTechToggleClick(e:MouseEvent):void
        {
            dispatch("toggleTechnical", "");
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
