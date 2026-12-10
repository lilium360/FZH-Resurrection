import data from "../../../../backend/catalogue.json";

// load_catalogue: the products by lower-case id, the reply of getProductCatalog, the receipts of
// the free products, the missions and the PSN entitlements of the paid content.

const FIELDS = ["productId", "category", "name", "unlockLevel", "cost", "klass"];
const entries = Array.isArray(data.products) ? data.products : [];

export const missions = Array.isArray(data.missions) ? data.missions : [];
export const paidContent = Array.isArray(data.entitlements) ? data.entitlements : [];
export const products = new Map(entries.map((e) => [e.productId.toLowerCase(), e]));
export const catalogueReply = entries.map((e) => Object.fromEntries(FIELDS.map((k) => [k, e[k]])));
export const freeReceipts = entries.filter((e) => e.free).map((e) => ({ productId: e.productId }));
