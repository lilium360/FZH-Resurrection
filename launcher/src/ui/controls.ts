import { btnRow, esc, row } from "./components";
import { has, t, th } from "../i18n";
import { I } from "./icons";
import { BIND_KEYS, GRIP, GRIP_KEYS } from "./meta";
import { S } from "./state";

/** The gun hand's controller (`g`) and the free hand's (`f`). */
type Hand = "g" | "f";
type Part = "trigger" | "grip" | "upper" | "lower" | "stick" | "menu";
/** The part it is on, the key as shown, what it does (`map.does`). */
type Line = [part: Part, key: string, does: string];

const control = (k: string, more = "", params = {}): string => t(`screen.gamepad.map.control.${k}`, params) + (more ? ` ${more}` : "");

let calibrating = false;
export const toggleCalibration = (): boolean => (calibrating = !calibrating);

function lines(name: (p: Part) => string, all: Line[], params = {}): string {
  return all
    .map(([part, key, does]) => {
      const note = `screen.gamepad.map.does.${does}.note`;
      return `<div class="b-ctl-l" data-part="${name(part)}"><kbd>${esc(key)}</kbd><div><b>${th(`screen.gamepad.map.does.${does}.label`)}</b>${has(note) ? `<small>${th(note, params)}</small>` : ""}</div></div>`;
    })
    .join("");
}

/** One controller as its holder sees it: the sticks are outside, the buttons and the grip inside. */
function controller(left: boolean, hand: Hand): string {
  const x = (v: number) => (left ? v : -v).toFixed(1);
  const part = (p: Part, shapes: string) => `<g class="pt ${hand}" data-part="${hand}-${p}">${shapes}</g>`;
  const button = (cx: number, cy: number, name: string) => `<circle cx="${x(cx)}" cy="${cy}" r="11.5"/><text x="${x(cx)}" y="${cy + 4.2}">${name}</text>`;
  const menu = `<circle cx="${x(-13)}" cy="29" r="7.5"/>`;
  return `<g transform="translate(${left ? 98 : 262} 108)">
    ${part("trigger", `<path d="M${x(-30)} -40C${x(-32)} -62 ${x(-20)} -71 ${x(0)} -71S${x(32)} -62 ${x(29)} -40Z"/>`)}
    <path class="bd" d="M${x(-38)} 26C${x(-40)} 70 ${x(-33)} 128 ${x(-27)} 154C${x(-23)} 172 ${x(17)} 172 ${x(21)} 154C${x(27)} 128 ${x(36)} 74 ${x(38)} 26Z"/>
    ${part("grip", `<rect x="${left ? 27 : -41}" y="58" width="14" height="42" rx="6.5"/>`)}
    <ellipse class="bd fc" cx="${x(4)}" cy="0" rx="59" ry="53"/>
    ${part("stick", `<circle cx="${x(-17)}" cy="-9" r="22"/><circle class="in" cx="${x(-17)}" cy="-9" r="13.5"/>`)}
    ${part("upper", button(37, -16, left ? "Y" : "B"))}${part("lower", button(25, 14, left ? "X" : "A"))}
    ${left ? part("menu", `${menu}<path class="ln" d="M-16.5 26.6h7M-16.5 29h7M-16.5 31.4h7"/>`) : menu.replace("<circle", '<circle class="bd"')}
  </g>`;
}

function picture(leftGun: boolean): string {
  const tag = (x: number, y: number, text: string, anchor = "middle") => `<text class="tg" x="${x}" y="${y}" text-anchor="${anchor}">${text}</text>`;
  const [gun, free] = [th("screen.gamepad.map.gunHand"), th("screen.gamepad.map.freeHand")];
  const name = (k: string) => esc(control(k));
  return `<svg class="b-ctl-pic" viewBox="0 16 360 290" role="img" aria-label="${th("screen.gamepad.map.yourControllers")}">
    ${controller(true, leftGun ? "g" : "f")}${controller(false, leftGun ? "f" : "g")}
    ${tag(98, 30, name("trigger"))}${tag(262, 30, name("trigger"))}
    ${tag(180, 190, name("grip"))}<path class="ld" d="M164 187H144M196 187H216"/>
    ${tag(4, 103, name("stick"), "start")}${tag(356, 103, name("stick"), "end")}
    ${tag(26, 160, name("menu"))}<path class="ld" d="M42 155L74 141"/>
    ${tag(95, 301, leftGun ? gun : free)}${tag(265, 301, leftGun ? free : gun)}
  </svg>`;
}

function map(leftGun: boolean, leftWalks: boolean): string {
  const [gunUp, gunLow, freeUp, freeLow] = leftGun ? ["Y", "X", "B", "A"] : ["B", "A", "Y", "X"];
  const [gunSide, freeSide] = leftGun ? ["left", "right"] : ["right", "left"];
  const menu: Line = ["menu", control("menu"), "menu"];
  const gun: Line[] = [
    ["grip", control("grip"), "hold"],
    ["trigger", control("trigger"), "fire"],
    ["upper", gunUp, "magazine"],
    ["lower", control("hold", "", { open: gunLow }), "invitation"],
  ];
  const free: Line[] = [
    ["grip", control("grip"), "interact"],
    ["grip", control("grip"), "grab"],
    ["grip", control("gripChest"), "equipment"],
    ["trigger", control("trigger"), "underbarrel"],
    ["upper", freeUp, "nextWeapon"],
    ["lower", freeLow, "tablet"],
  ];
  const turning: Line[] = [
    ["stick", control("stick", "←→"), "turn"],
    ["stick", control("stick", "↓"), "crouch"],
    ["stick", control("stick", "↑"), "attachment"],
    ["stick", control("stickClick"), "melee"],
  ];
  const walking: Line[] = [
    ["stick", control("stick"), "walk"],
    ["stick", control("stickClick"), "sprint"],
  ];
  // The sticks go by the player's own choice, not by the gun hand.
  const gunWalks = leftGun === leftWalks;
  gun.push(...(gunWalks ? walking : turning));
  free.push(...(gunWalks ? turning : walking));
  const both: Line[] = [
    ["stick", control("bothClick"), "resetView"],
    ["stick", control("bothHold"), "calibrate"],
  ];
  const gear: Line[] = [
    ["grip", control("gripHip"), "shells"],
    ["grip", control("grip"), "rack"],
    ["grip", control("gripTrigger"), "phone"],
  ];
  const watching: Line[] = [
    ["stick", control("stick", "←→↑"), "camera"],
    ["stick", control("stick", "↓"), "leave"],
    ["lower", gunLow, "nextObjective"],
  ];
  // The menu button is on the left controller, whichever hand holds the gun.
  (leftGun ? gun : free).push(menu);
  const side = (s: string) => ({ side: t(`screen.gamepad.map.side.${s}`) });
  const chest = { first: t(`screen.gamepad.map.chestSide.${freeSide}`), second: t(`screen.gamepad.map.chestSide.${gunSide}`) };
  const group = (dot: string, title: string, content: string) => `<h6><i class="b-ctl-dot ${dot}"></i>${title}</h6>${content}`;
  return (
    group("g", th("screen.gamepad.map.gunHandSide", side(gunSide)), lines((p) => `g-${p}`, gun, { open: gunLow, no: gunUp })) +
    group("f", th("screen.gamepad.map.freeHandSide", side(freeSide)), lines((p) => `f-${p}`, free, chest)) +
    group("", th("screen.gamepad.map.gear"), lines((p) => `f-${p}`, gear)) +
    group("", th("screen.gamepad.map.bothHands"), lines(() => "sticks", both)) +
    group("", th("screen.gamepad.map.watching"), lines((p) => `${p === "stick" && gunWalks ? "f" : "g"}-${p}`, watching))
  );
}

function calibration(): string {
  const own = GRIP_KEYS.some((k) => Math.abs(S[k] - GRIP[k]) > 1e-9);
  return `<div class="b-rows b-ctl-cal ${calibrating ? "open" : ""}"><button class="b-ctl-sum" data-calibration aria-expanded="${calibrating}"><span class="ic">${I("aim", 18)}</span><span><b>${th("screen.gamepad.map.calibrationTitle")}</b><span class="chip ${own ? "acc" : ""}">${th(own ? "screen.gamepad.map.calibrationOwn" : "screen.gamepad.map.calibrationDefault")}</span><small>${th("screen.gamepad.map.calibrationHow")}</small></span>${I("chev", 18)}</button>${
    calibrating
      ? `<div class="b-ctl-grip"><div class="b-calh"><p class="b-note">${th("screen.gamepad.map.calibrationSave")}</p><button class="btn sm" data-grip>${th("screen.gamepad.reset")}</button></div><div class="b-ctl-two">${GRIP_KEYS.map((k) => row(k)).join("")}</div></div>`
      : ""
  }</div>`;
}

/** The Controllers screen with the full VR controls: the choices the player has, what each control does and the rifle's calibration. */
export function fixedControls(): string {
  const leftGun = S.gunHand === "left";
  return `<div class="b-ctl"><div class="b-rows b-ctl-two">${row("gunHand")}${row("walkStick")}${row("walkDirection")}</div>
   <div class="b-rows b-ctl-map"><div class="b-ctl-side"><h6>${th("screen.gamepad.map.yourControllers")}</h6>${picture(leftGun)}<p class="b-note">${th("screen.gamepad.map.hover")}</p></div><div class="b-ctl-list">${map(leftGun, S.walkStick === "left")}</div></div>
   ${calibration()}</div>`;
}

/** What the controllers do besides the button map: the key, what it does. */
const others = (): string => {
  const open = S.bindCross === "a" ? btnRow(esc(control("hold", "", { open: "A" })), th("screen.gamepad.classic.invitation"), `<b>${th("screen.gamepad.map.does.invitation.label")}</b>`) : "";
  return (
    open +
    btnRow(esc(control("bothClick")), th("screen.gamepad.classic.resetView"), `<b>${th("screen.gamepad.map.does.resetView.label")}</b>`) +
    btnRow(esc(control("bothHold")), th("screen.gamepad.map.does.calibrate.note"), `<b>${th("screen.gamepad.map.does.calibrate.label")}</b>`)
  );
};

/** The Controllers screen with the classic controls: the button map, which is the player's to change. */
export function classicControls(): string {
  const bound = BIND_KEYS.map((k) => S[k]);
  const used = bound.filter((v) => v !== "none");
  const warning = (on: boolean, key: string): string => (on ? `<p class="b-note warn">${I("alert", 13)}${th(key)}</p>` : "");
  return `<div class="b-ctl"><div class="b-rows">${row("walkDirection")}</div>
   <div class="b-rows"><div class="b-calh"><h6>${th("screen.gamepad.classic.bindings")}</h6><button class="btn sm" data-binds>${th("screen.gamepad.classic.bindingsReset")}</button></div>
   <p class="b-note b-sub">${th("screen.gamepad.classic.bindingsNote")}</p>
   ${warning(new Set(used).size !== used.length, "screen.gamepad.classic.duplicate")}${warning(used.length !== bound.length, "screen.gamepad.classic.unbound")}
   <div class="b-ctl-two">${BIND_KEYS.map((k) => row(k)).join("")}${row("dpadShift")}</div>${others()}</div>
   ${calibration()}</div>`;
}

/** Lights the part of the controllers under the pointer and its lines in the map, or a line's part. */
export function lightControls(root: HTMLElement, under: Element): void {
  const part = under.closest<HTMLElement>("[data-part]")?.dataset.part;
  for (const el of root.querySelectorAll<HTMLElement | SVGElement>("[data-part]")) {
    const own = el.dataset.part ?? "";
    el.classList.toggle("hi", !!part && (own === part || (part === "sticks" && own.endsWith("-stick") && el instanceof SVGElement)));
  }
}
