/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PS_SCHEMA_H
#define PS_SCHEMA_H
#define PS_MEDIA_SCHEMA "CREATE TABLE medium(id INTEGER PRIMARY KEY CHECK(id=1),profile TEXT,code INTEGER," \
    "heads INTEGER,spt INTEGER,tracks INTEGER,flags INTEGER,seed INTEGER,wear REAL," \
    "epoch REAL,extra REAL);" \
    "CREATE TABLE recording(lba INTEGER PRIMARY KEY,fingerprint INTEGER,digest INTEGER," \
    "born REAL,rpm REAL,radius REAL,current REAL,spacing REAL,offset REAL," \
    "clock REAL,nominal REAL,rise REAL,hc REAL,precomp REAL,pw50 REAL," \
    "age REAL,center REAL,width REAL,depth REAL,stimulus BLOB);" \
    "CREATE TABLE coating(lba INTEGER PRIMARY KEY,center REAL,width REAL,depth REAL);" \
    "PRAGMA application_id=1347634737;PRAGMA user_version=1;"
/* Rowid leaf pages allow a typical compact tile to fit inline. */
#define PS_RING_SCHEMA "CREATE TABLE IF NOT EXISTS ring_meta(id INTEGER PRIMARY KEY,version,cylinders,heads);" \
    "CREATE TABLE IF NOT EXISTS ring_tiles(band INTEGER,tile INTEGER,passes INTEGER," \
    "crc INTEGER,data BLOB,PRIMARY KEY(band,tile));" \
    "CREATE TABLE IF NOT EXISTS ring_scars(c0,c1,h0,h1,at,span,depth);" \
    "CREATE TABLE IF NOT EXISTS ring_redo(id INTEGER PRIMARY KEY,hash INTEGER,token BLOB);" \
    "CREATE TABLE IF NOT EXISTS ring_origin(id INTEGER PRIMARY KEY,blank INTEGER);"
#endif
