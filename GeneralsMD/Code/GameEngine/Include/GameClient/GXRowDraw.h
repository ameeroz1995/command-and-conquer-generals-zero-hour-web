// GXRowDraw.h: shared drawing path for short-lived things the logic keeps as rows, not objects
// (clientDebris pieces, combat projectile rows). Switch rowDraw (third word bit 13). No Drawable: each
// row is one pooled W3D render object, reused per model and color, so nothing is created per piece once
// the pool is warm; the renderer's same-mesh batching draws equal models together. Drawing only:
// nothing here reads or changes game state, and anything random uses client random.
//
// Keys are the producer's own row ids; OR in a lane tag so producers never clash.
#pragma once

class ThingTemplate;
class FXList;
class Matrix3D;

enum { GXROW_LANE_DEBRIS = 0x10000000u, GXROW_LANE_PROJECTILE = 0x20000000u, GXROW_LANE_HULK = 0x30000000u };

struct GXRowSpawn
{
	UnsignedInt key;
	const char *model;            // W3D model name
	const ThingTemplate *tmpl;    // for scale, may be null
	UnsignedInt color;            // house color or 0
	Int shadowType;               // ShadowType, SHADOW_NONE = 0
	const char *animInitial, *animFlying, *animFinal;   // optional, debris style ("STOP" final = hold flying)
	const FXList *fxFinal;        // played once when the row lands (gxRowLanded)
	const char *trail;            // particle system template following the row, or null (missile: ProjectileExhaust)
	const char *jammedFx;         // particle system template at the root while GXROW_JAMMED is set, or null
	const Matrix3D *xf;           // start transform
};

Bool gxRowDrawOn();               // the rowDraw switch
Bool gxRowFadeOn();               // the rowFade switch: rows can be drawn see-through (gxRowAlpha)
void gxRowAlpha(UnsignedInt key, Real alpha);   // 1 = solid; < 1 goes through the see-through pass
void gxRowSpawn(const GXRowSpawn &s);
void gxRowMove(UnsignedInt key, const Matrix3D &xf);   // once per logic tick while the row lives
enum { GXROW_JAMMED = 1 };
void gxRowFlags(UnsignedInt key, UnsignedInt flags);   // on change only; GXROW_JAMMED shows jammedFx
void gxRowLanded(UnsignedInt key);                   // debris: switch to the final anim and play fxFinal
void gxRowEnd(UnsignedInt key);                      // row gone: model back to the pool, trail stops and fades
void gxRowReset();                                   // end of a game

// Projectile rows (combat's missile rows): spawn from the object template's W3DModelDraw the way the
// missile's Drawable looks: default-state model and its particle-system bones, the JAMMED state's
// particle-system bone as jammedFx (shown with GXROW_JAMMED), the template's shadow, house color only
// when the draw allows it. exhaust: the weapon's ProjectileExhaust template name, or null. Every row
// system follows the row's full transform (orientation and between-tick spread), like an attached one.
// FALSE when the template has no model draw (nothing spawned). Move / flags / end as for any row.
Bool gxRowSpawnTemplate(UnsignedInt key, const ThingTemplate *tmpl, UnsignedInt color, const Matrix3D &xf, const char *exhaust);

// Hulk rows (clientHulks, GXClientHulk.h): as gxRowSpawnTemplate (default-state model, its particle-system
// bones, house color only when the draw allows it), plus the husk's damaged/rubble look: the RUBBLE state's
// particle-system bones and the worst body state's TransitionDamageFX particle systems (at their bone, or at
// one of the prefixed bones picked with client random). shadowType: SHADOW_NONE = the template's own.
// psys: the nugget's ParticleSystem following the row, or null.
Bool gxRowSpawnHulk(UnsignedInt key, const ThingTemplate *tmpl, UnsignedInt color, Int shadowType, const Matrix3D &xf, const char *psys);
