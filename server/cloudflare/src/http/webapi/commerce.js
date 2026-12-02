import { unixSeconds } from "../../clock.js";
import { qtJson } from "../qjson.js";
import { qtInt, trimmed } from "../query.js";
import { callerTitleId, clientOf, isSelf, jsonError } from "./common.js";
import { isActive, listVisible } from "./entitlements.js";

// webapi_routes_commerce.cpp and commerce_db.cpp

const COM_INVALID_PARAMETER = 3165957;
const COM_NOT_AUTHORIZED = 3166052;
const ANNOTATION_RED_BAG = 0x80000000;
const ANNOTATION_BLUE_BAG = 0x40000000;
const DEFAULT_PAGE_SIZE = 20;
const MAX_PAGE_SIZE = 1000;
const INT_MAX = 0x7fffffff;
const LABEL = /^[A-Za-z0-9_]{1,32}$/;

const invalidParameter = (name) => jsonError(400, COM_INVALID_PARAMETER, `Invalid Parameter (${name})`);
const notAuthorized = () => jsonError(403, COM_NOT_AUTHORIZED, "Not authorized");

// ParseOptions: the options, or { bad } naming the first invalid parameter.
function parseOptions(query) {
    const o = { serviceLabel: 0, start: 0, size: DEFAULT_PAGE_SIZE, sort: "", descending: false, discounts: false, useFree: false, useCurrencySymbol: false };
    const int = (name, min, max) => {
        if (!query.has(name)) return undefined;
        const v = qtInt(query.value(name));
        return v !== null && v >= min && v <= max ? v : null;
    };
    const bool = (name) => {
        if (!query.has(name)) return undefined;
        const v = query.value(name);
        return v === "true" ? true : v === "false" ? false : null;
    };
    for (const name of ["serviceLabel", "service_label"]) {
        const v = int(name, 0, INT_MAX);
        if (v === null) return { bad: name };
        if (v !== undefined) o.serviceLabel = v;
    }
    for (const [name, key, min, max] of [
        ["start", "start", 0, INT_MAX],
        ["size", "size", 1, MAX_PAGE_SIZE],
    ]) {
        const v = int(name, min, max);
        if (v === null) return { bad: name };
        if (v !== undefined) o[key] = v;
    }
    if (query.has("sort")) {
        o.sort = query.value("sort");
        if (!["name", "price", "release_date"].includes(o.sort)) return { bad: "sort" };
    }
    if (query.has("direction")) {
        const d = query.value("direction");
        if (d !== "asc" && d !== "desc") return { bad: "direction" };
        o.descending = d === "desc";
    }
    if (query.has("flag")) {
        if (query.value("flag") !== "discounts") return { bad: "flag" };
        o.discounts = true;
    }
    for (const name of ["useFree", "useCurrencySymbol", "keepHtmlTag"]) {
        const v = bool(name);
        if (v === null) return { bad: name };
        if (v !== undefined && name !== "keepHtmlTag") o[name] = v;
    }
    return { options: o };
}

const productId = (titleId, serviceLabel, label) =>
    `XX0000-${titleId === "" ? "XXXX00000" : titleId}_${String(serviceLabel).padStart(2, "0")}-${label}`;

const displayPrice = (o) => (o.useFree ? "Free" : o.useCurrencySymbol ? "0.00USD" : "0.00");

function productContainer(label, titleId, o, owned, now) {
    const id = productId(titleId, o.serviceLabel, label);
    let annotation = 0;
    let annotationName = "NONE";
    let usesLeft = 0;
    if (owned && isActive(owned, now)) {
        if (owned.is_consumable !== 0) {
            annotation = ANNOTATION_BLUE_BAG;
            annotationName = "BLUE_BAG";
            usesLeft = owned.use_limit;
        } else {
            annotation = ANNOTATION_RED_BAG;
            annotationName = "RED_BAG";
        }
    }
    const sku = {
        annotation,
        annotation_name: annotationName,
        count_until_expiration: usesLeft,
        display_price: displayPrice(o),
        downloadable: false,
        id: `${id}-U001`,
        is_purchaseable: false,
        label: "U001",
        name: label,
        platforms: [0],
        price: 0,
        product_id: id,
        sku_type: 0,
        skuAvailabilityOverrideFlag: false,
        type: "standard",
        use_count: 0,
    };
    if (o.discounts) sku.is_plus_price = false;
    return {
        age_limit: 0,
        container_type: "product",
        content_descriptors: [],
        content_rating: {},
        content_type: "1",
        images: [],
        label,
        links: [],
        long_desc: "",
        name: label,
        provider_name: "",
        restricted: false,
        size: 0,
        sku_links: [],
        skus: [sku],
        star_rating: { count: null, score: "0.00", total: "0" },
        start: 0,
        total_results: 0,
    };
}

function recordRequested(hub, titleId, serviceLabel, labels, now) {
    hub.ctx.storage.transactionSync(() => {
        for (const label of labels) {
            hub.ctx.storage.sql.exec(
                `INSERT INTO commerce_label(title_id, service_label, label, first_seen, last_seen, requests) VALUES(?, ?, ?, ?, ?, 1)
                 ON CONFLICT(title_id, service_label, label) DO UPDATE SET last_seen=excluded.last_seen, requests=requests+1`,
                titleId,
                serviceLabel,
                label,
                now,
                now,
            );
        }
    });
}

function products(hub, ctx, auth, query, [userKey, labelList]) {
    if (!isSelf(userKey, auth)) return notAuthorized();
    const { bad, options: o } = parseOptions(query);
    if (bad) return invalidParameter(bad);
    const labels = [];
    for (const raw of labelList.split(":")) {
        const label = trimmed(raw);
        if (!LABEL.test(label)) return invalidParameter("label");
        if (!labels.includes(label)) labels.push(label);
    }
    const titleId = callerTitleId(hub, auth.userId);
    const now = unixSeconds();
    recordRequested(hub, titleId, o.serviceLabel, labels, now);
    const owned = new Map(listVisible(hub, auth.userId, titleId, o.serviceLabel).map((e) => [e.label, e]));
    return qtJson(
        200,
        labels.map((label) => productContainer(label, titleId, o, owned.get(label), now)),
    );
}

function topCategory(hub, ctx, auth, query, [userKey]) {
    if (!isSelf(userKey, auth)) return notAuthorized();
    const { bad, options: o } = parseOptions(query);
    if (bad) return invalidParameter(bad);
    const titleId = callerTitleId(hub, auth.userId);
    const labels = hub.ctx.storage.sql
        .exec("SELECT label FROM commerce_label WHERE title_id=? AND service_label=? ORDER BY label", titleId, o.serviceLabel)
        .toArray()
        .map((r) => r.label);
    for (const e of listVisible(hub, auth.userId, titleId, o.serviceLabel)) {
        if (!labels.includes(e.label)) labels.push(e.label);
    }
    labels.sort();
    if (o.descending) labels.reverse();
    const total = labels.length;
    const first = Math.min(o.start * o.size, total);
    const last = Math.min(first + o.size, total);
    const links = labels.slice(first, last).map((label) => ({
        container_type: "product",
        content_type: "1",
        images: [],
        label,
        name: label,
        url: `${ctx.url.origin}/v1/users/me/container/${label}`,
    }));
    const name = clientOf(hub, auth.userId)?.titleName || titleId;
    return qtJson(200, [
        {
            age_limit: 0,
            container_type: "category",
            content_rating: {},
            images: [],
            label: "",
            links,
            long_desc: name,
            name,
            restricted: false,
            size: links.length,
            sku_links: [],
            sort: "static",
            start: o.start,
            total_results: total,
        },
    ]);
}

export function register(router, withAuth) {
    router.add("GET", "/v1/users/<arg>/container/<arg>", withAuth(products));
    router.add("GET", "/v1/users/<arg>/container", withAuth(topCategory));
}
