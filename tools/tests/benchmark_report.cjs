// Optional headless UI check. Supply a generated comparison, including a baseline.
const {chromium} = require("playwright-core");
const assert = require("node:assert/strict");
const {pathToFileURL} = require("node:url");

async function test() {
    const browser = await chromium.launch({headless: true});
    try {
        for (const width of [1440, 820, 375, 320]) {
            const page = await browser.newPage({viewport: {width, height: 900}, offline: true});
            const errors = [];
            page.on("pageerror", e => errors.push(e.message));
            page.setDefaultTimeout(3500);
            await page.goto(pathToFileURL(process.argv[2]).href);
            const count = () => page.locator("#body tr").count();
            const fits = () => page.evaluate(() => document.documentElement.scrollWidth <= innerWidth);
            assert.equal(await count(), 50);
            assert.ok(await fits(), "page overflow at " + width);
            assert.equal(await page.locator("th[aria-sort]").getAttribute("aria-sort"), "descending");
            await page.locator("#growth button").filter({hasText: "spawn.distinct"}).click();
            assert.equal(await count(), 4);
            await page.locator("#body button").first().click();
            assert.equal(await count(), 5);
            assert.ok(await fits());
            assert.match(await page.locator("#body").innerText(), /Trial 3/);
            await page.locator("#body button").first().click();
            await page.getByRole("button", {name: "Δ median", exact: true}).click();
            assert.match(await page.locator("th[aria-sort]").innerText(), /Δ median/);
            await page.locator("#search").fill("unmatched");
            assert.match(await page.locator("#body").innerText(), /No matching cases/);
            await page.locator("#clear").click();
            assert.equal(await count(), 50);
            await page.locator("#filter").selectOption("alloc");
            assert.ok(await count() < 50 && await count() > 1);
            await page.locator("summary").click();
            assert.ok(await page.locator("#meta").isVisible());
            assert.ok(await fits());
            assert.deepEqual(errors, []);
            await page.close();
            console.log("PASS " + width + "px");
        }
    } finally {
        await browser.close();
    }
}
test().catch(e => { console.error(e); process.exitCode = 1; });
