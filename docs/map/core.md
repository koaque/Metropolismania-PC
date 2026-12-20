# core

Shared base classes and startup code: the base object constructor, a pair helper and the static initializer that
constructs the 256 member status entries (`family`).

<!-- Generated below by tools/map_docs.py from config/port_status.csv. Edit function notes there, not here. -->

## Functions

4 functions (verified 4). Blocks: 1 can reach a thread switch, 0 make indirect calls that were not followed; both wait for native threading (P6) before porting.

| Address | Function | Size | Blocks | Notes |
|---|---|---:|---|---|
| `0x0012AB40` | `void *mm_BaseObject_dtor(void *object, int16_t deleteFlag)` | 68 | yes | common base destructor: delete when the flag is > 0 |
| `0x0012AB90` | `void *mm_BaseObject_ctor(void *object)` | 8 | no | common base constructor: returns this |
| `0x0013BAB0` | `EventTypeId *mm_Pair_ctor(EventTypeId *pair)` | 16 | no | two-byte element constructor (array init) |
| `0x001BAEA0` | `void mm_StaticInit_MemberStatus(void)` | 32 | no | constructs the 256 member status entries (memberStatus): mm_TalkStatus_ctor on each 4-byte entry |
