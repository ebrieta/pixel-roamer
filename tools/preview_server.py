"""Local live-radio preview. Run: python3 tools/preview_server.py
Binds to 127.0.0.1. Scheduled recordings use the configured data directory.
"""
import argparse
import collections
import copy
import datetime
import hmac
import http.server
import json
import os
import pathlib
import random
import re
import select
import socket
import shutil
import sys
import subprocess
import tempfile
import threading
import time
import urllib.parse
import catalog
import math
import large_catalog
from recordings import AUDIO_TYPES, Recorder, clip_span
import concurrent.futures

TIMEZONE_PATH=pathlib.Path(__file__).resolve().parents[1]/'assets/station-timezones.json'
TIMEZONES=json.loads(TIMEZONE_PATH.read_text()) if TIMEZONE_PATH.exists() else {}
def station_timezone(station):
    meta=TIMEZONES.get(station.get('id'),{})
    return meta.get('timezone','') if station.get('hasGeo') and meta.get('longitude')==station.get('longitude') and meta.get('latitude')==station.get('latitude') else ''

# Country centroids (lon, lat, spread_deg) + major city keyword matchers so the
# ~22K stations without raw geo_lat/geo_long in Radio-Browser still appear in
# realistic geographic locations when exploring the 3D globe.
COUNTRY_COORDS={
    'CN':(114.3,34.3,7.5),'JP':(138.2,36.2,2.4),'HK':(114.17,22.32,0.10),'TW':(121.0,23.8,0.8),
    'KR':(127.4,36.8,1.0),'SG':(103.85,1.35,0.08),'MY':(101.9,3.9,1.4),'TH':(100.9,14.8,2.2),
    'VN':(106.3,16.2,2.2),'ID':(110.4,-6.9,4.5),'PH':(121.8,13.6,2.0),'IN':(78.9,21.1,6.5),
    'PK':(71.5,30.4,3.0),'BD':(90.4,23.8,1.0),'LK':(80.7,7.9,0.7),'NP':(84.1,28.4,1.2),
    'MM':(96.1,19.8,2.0),'KH':(104.9,12.6,1.2),'KP':(125.8,39.0,0.8),'MN':(106.9,47.9,3.0),
    'AU':(146.5,-33.0,5.5),'NZ':(174.8,-40.9,2.0),
    'GB':(-1.5,52.8,2.0),'IE':(-7.7,53.3,1.2),'FR':(2.3,46.6,3.0),'DE':(10.4,51.2,2.5),
    'NL':(5.3,52.1,0.9),'BE':(4.5,50.8,0.7),'LU':(6.1,49.8,0.2),'CH':(8.2,46.8,0.9),
    'AT':(14.5,47.5,1.4),'IT':(12.6,42.5,2.6),'ES':(-3.7,40.4,3.0),'PT':(-8.2,39.6,1.2),
    'SE':(16.3,60.1,3.0),'NO':(10.4,61.5,2.8),'DK':(10.0,56.0,1.1),'FI':(25.7,62.9,2.5),
    'IS':(-19.0,64.9,1.8),'PL':(19.4,52.1,2.4),'CZ':(15.5,49.8,1.3),'SK':(19.7,48.7,1.2),
    'HU':(19.5,47.2,1.4),'RO':(25.0,45.9,2.0),'BG':(25.5,42.7,1.5),'GR':(22.9,39.1,1.8),
    'HR':(16.0,45.1,1.3),'RS':(20.9,44.0,1.2),'SI':(14.8,46.1,0.7),'BA':(17.7,43.9,0.9),
    'UA':(31.2,49.0,3.8),'BY':(27.9,53.7,1.8),'LT':(23.9,55.2,1.0),'LV':(24.6,56.9,1.0),
    'EE':(25.0,58.6,0.9),'MD':(28.8,47.0,0.6),'AL':(20.0,41.2,0.6),'MK':(21.7,41.6,0.5),
    'RU':(44.0,56.2,9.0),'TR':(32.9,39.3,3.5),'KZ':(67.0,48.0,5.0),'GE':(43.5,42.0,1.2),
    'AM':(44.5,40.2,0.5),'AZ':(47.6,40.4,1.2),'CY':(33.4,35.1,0.4),
    'US':(-96.0,38.5,11.0),'CA':(-86.0,49.5,9.0),'MX':(-101.5,21.8,4.8),'CU':(-79.5,22.0,1.8),
    'PR':(-66.5,18.2,0.5),'DO':(-70.2,18.9,0.8),'JM':(-77.3,18.1,0.5),'GT':(-90.2,15.8,0.9),
    'CR':(-84.0,9.9,0.8),'PA':(-80.1,8.5,0.9),'HN':(-86.2,15.2,1.0),'SV':(-88.9,13.8,0.5),
    'NI':(-85.2,12.9,0.9),'CO':(-74.1,4.6,2.8),'VE':(-66.6,7.1,2.6),'EC':(-78.2,-1.8,1.5),
    'PE':(-75.0,-9.2,3.0),'BO':(-64.7,-16.3,2.5),'CL':(-70.7,-33.4,3.5),'AR':(-63.6,-34.6,4.5),
    'UY':(-56.0,-32.5,1.2),'PY':(-58.4,-23.4,1.5),'BR':(-47.9,-18.8,7.0),
    'ZA':(24.7,-29.0,3.5),'EG':(31.2,27.0,2.2),'MA':(-6.8,32.0,2.0),'DZ':(3.0,32.0,3.0),
    'TN':(9.5,34.0,1.0),'NG':(7.5,9.0,2.5),'KE':(37.9,-0.5,2.0),'GH':(-1.0,7.9,1.2),
    'ET':(39.5,9.0,2.2),'TZ':(34.9,-6.4,2.2),'AE':(54.4,24.4,1.0),'SA':(45.1,24.0,4.0),
    'IL':(34.9,31.5,0.6),'JO':(36.2,31.2,0.8),'LB':(35.8,33.9,0.4),'IQ':(43.7,33.2,2.0),
    'IR':(53.7,32.4,3.5),'QA':(51.2,25.3,0.3),'KW':(47.5,29.3,0.4),'OM':(57.5,21.5,1.5),
}
CITY_HINTS=(
    ('beijing',116.40,39.90,'CN'),('北京',116.40,39.90,'CN'),('cnr',116.40,39.90,'CN'),('cri',116.40,39.90,'CN'),
    ('shanghai',121.47,31.23,'CN'),('上海',121.47,31.23,'CN'),('guangzhou',113.26,23.13,'CN'),('广州',113.26,23.13,'CN'),('广东',113.26,23.13,'CN'),
    ('shenzhen',114.06,22.54,'CN'),('深圳',114.06,22.54,'CN'),('chengdu',104.07,30.67,'CN'),('四川',104.07,30.67,'CN'),('成都',104.07,30.67,'CN'),
    ('chongqing',106.55,29.56,'CN'),('重庆',106.55,29.56,'CN'),('hangzhou',120.15,30.27,'CN'),('浙江',120.15,30.27,'CN'),('杭州',120.15,30.27,'CN'),
    ('nanjing',118.80,32.06,'CN'),('江苏',118.80,32.06,'CN'),('南京',118.80,32.06,'CN'),('suzhou',120.58,31.30,'CN'),('苏州',120.58,31.30,'CN'),
    ('wuhan',114.31,30.59,'CN'),('湖北',114.31,30.59,'CN'),('武汉',114.31,30.59,'CN'),('tianjin',117.20,39.13,'CN'),('天津',117.20,39.13,'CN'),
    ('xian',108.94,34.34,'CN'),('西安',108.94,34.34,'CN'),('陕西',108.94,34.34,'CN'),('qingdao',120.38,36.07,'CN'),('山东',117.00,36.65,'CN'),
    ('xiamen',118.09,24.48,'CN'),('福建',119.30,26.08,'CN'),('changsha',112.94,28.23,'CN'),('湖南',112.94,28.23,'CN'),
    ('shenyang',123.43,41.80,'CN'),('辽宁',123.43,41.80,'CN'),('harbin',126.64,45.75,'CN'),('黑龙江',126.64,45.75,'CN'),
    ('kunming',102.83,24.88,'CN'),('云南',102.83,24.88,'CN'),('henan',113.62,34.75,'CN'),('河南',113.62,34.75,'CN'),
    ('hong kong',114.17,22.32,None),('rthk',114.17,22.32,None),('香港',114.17,22.32,None),
    ('taipei',121.56,25.03,None),('台北',121.56,25.03,None),('臺北',121.56,25.03,None),('taichung',120.67,24.15,'TW'),('kaohsiung',120.30,22.63,'TW'),
    ('tokyo',139.69,35.69,None),('東京',139.69,35.69,None),('shibuya',139.70,35.66,None),('j-wave',139.73,35.66,None),
    ('setagaya',139.65,35.65,'JP'),('shinjuku',139.70,35.69,'JP'),('ginza',139.77,35.67,'JP'),('akihabara',139.77,35.70,'JP'),
    ('roppongi',139.73,35.66,'JP'),('ikebukuro',139.71,35.73,'JP'),('musashino',139.56,35.71,'JP'),('fuchu',139.48,35.67,'JP'),
    ('yokohama',139.64,35.44,'JP'),('横浜',139.64,35.44,'JP'),('kawasaki',139.70,35.53,'JP'),
    ('kamakura',139.55,35.32,'JP'),('鎌倉',139.55,35.32,'JP'),('shonan',139.47,35.33,'JP'),('湘南',139.47,35.33,'JP'),
    ('chiba',140.12,35.61,'JP'),('千葉',140.12,35.61,'JP'),('saitama',139.65,35.86,'JP'),('埼玉',139.65,35.86,'JP'),
    ('osaka',135.50,34.69,None),('大阪',135.50,34.69,None),('kyoto',135.77,35.01,None),('京都',135.77,35.01,None),
    ('kobe',135.20,34.69,'JP'),('神戸',135.20,34.69,'JP'),('nagoya',136.91,35.18,'JP'),('名古屋',136.91,35.18,'JP'),
    ('fukuoka',130.40,33.59,'JP'),('福岡',130.40,33.59,'JP'),('sapporo',141.35,43.06,'JP'),('札幌',141.35,43.06,'JP'),
    ('hokkaido',141.35,43.06,'JP'),('北海道',141.35,43.06,'JP'),('sendai',140.87,38.27,'JP'),('仙台',140.87,38.27,'JP'),
    ('hiroshima',132.46,34.39,'JP'),('広島',132.46,34.39,'JP'),('okinawa',127.68,26.21,'JP'),('naha',127.68,26.21,'JP'),
    ('shizuoka',138.38,34.98,'JP'),('niigata',139.04,37.92,'JP'),('kanazawa',136.66,36.56,'JP'),('kumamoto',130.71,32.80,'JP'),
    ('kagoshima',130.56,31.60,'JP'),('okayama',133.92,34.66,'JP'),('takamatsu',134.04,34.34,'JP'),('matsumoto',137.97,36.24,'JP'),
    ('seoul',126.98,37.57,None),('incheon',126.71,37.46,'KR'),('busan',129.08,35.18,'KR'),('daegu',128.60,35.87,'KR'),
    ('singapore',103.85,1.35,None),('macau',113.54,22.20,None),('澳门',113.54,22.20,None),
    ('dalian',121.61,38.91,'CN'),('大连',121.61,38.91,'CN'),('ningbo',121.55,29.87,'CN'),('宁波',121.55,29.87,'CN'),
    ('zhengzhou',113.62,34.75,'CN'),('郑州',113.62,34.75,'CN'),('jinan',117.00,36.65,'CN'),('济南',117.00,36.65,'CN'),
    ('hefei',117.23,31.82,'CN'),('合肥',117.23,31.82,'CN'),('fuzhou',119.30,26.08,'CN'),('福州',119.30,26.08,'CN'),
    ('bangkok',100.50,13.76,None),('jakarta',106.85,-6.21,None),('manila',120.98,14.60,None),('kuala lumpur',101.69,3.14,None),
    ('london',-0.13,51.51,'GB'),('bbc',-0.13,51.51,'GB'),('manchester',-2.24,53.48,'GB'),('edinburgh',-3.19,55.95,'GB'),('glasgow',-4.25,55.86,'GB'),
    ('dublin',-6.26,53.35,'IE'),('paris',2.35,48.86,'FR'),('lyon',4.84,45.76,'FR'),('marseille',5.37,43.30,'FR'),
    ('berlin',13.40,52.52,'DE'),('munich',11.58,48.14,'DE'),('münchen',11.58,48.14,'DE'),('bayern',11.58,48.14,'DE'),
    ('hamburg',9.99,53.55,'DE'),('frankfurt',8.68,50.11,'DE'),('köln',6.96,50.94,'DE'),('cologne',6.96,50.94,'DE'),
    ('amsterdam',4.90,52.37,'NL'),('brussels',4.35,50.85,'BE'),('zurich',8.54,47.37,'CH'),('zürich',8.54,47.37,'CH'),('geneva',6.14,46.20,'CH'),
    ('vienna',16.37,48.21,'AT'),('wien',16.37,48.21,'AT'),('madrid',-3.70,40.42,'ES'),('barcelona',2.17,41.39,'ES'),
    ('rome',12.50,41.90,'IT'),('roma',12.50,41.90,'IT'),('milan',9.19,45.46,'IT'),('milano',9.19,45.46,'IT'),
    ('stockholm',18.07,59.33,'SE'),('oslo',10.75,59.91,'NO'),('copenhagen',12.57,55.68,'DK'),('helsinki',24.94,60.17,'FI'),
    ('warsaw',21.01,52.23,'PL'),('prague',14.44,50.08,'CZ'),('athens',23.73,37.98,'GR'),('istanbul',28.98,41.01,'TR'),('moscow',37.62,55.76,'RU'),
    ('new york',-74.01,40.71,'US'),('nyc',-74.01,40.71,'US'),('los angeles',-118.24,34.05,'US'),('san francisco',-122.42,37.77,'US'),('somafm',-122.42,37.77,'US'),
    ('chicago',-87.63,41.88,'US'),('seattle',-122.33,47.61,'US'),('boston',-71.06,42.36,'US'),('miami',-80.19,25.76,'US'),('austin',-97.74,30.27,'US'),
    ('toronto',-79.38,43.65,'CA'),('vancouver',-123.12,49.28,'CA'),('montreal',-73.57,45.50,'CA'),
    ('sao paulo',-46.63,-23.55,'BR'),('são paulo',-46.63,-23.55,'BR'),('rio de janeiro',-43.17,-22.91,'BR'),('buenos aires',-58.38,-34.60,'AR'),
    ('sydney',151.21,-33.87,'AU'),('melbourne',144.96,-37.81,'AU'),('brisbane',153.03,-27.47,'AU'),('perth',115.86,-31.95,'AU'),
    ('auckland',174.76,-36.85,'NZ'),('johannesburg',28.05,-26.20,'ZA'),('cape town',18.42,-33.92,'ZA'),('cairo',31.24,30.04,'EG'),('dubai',55.27,25.20,'AE'),
)

# Real weighted major city anchors per country (lon, lat, weight) so stations without raw
# GPS coordinates land accurately on real urban light clusters instead of oceans or mountains.
COUNTRY_CITIES={
    'JP':((139.69,35.69,42),(135.50,34.69,18),(136.91,35.18,10),(130.40,33.59,8),(141.35,43.06,7),(139.64,35.44,6),(135.77,35.01,5),(140.87,38.27,4)),
    'CN':((116.40,39.90,22),(121.47,31.23,20),(113.26,23.13,12),(114.06,22.54,10),(104.07,30.67,8),(120.15,30.27,7),(114.31,30.59,6),(118.80,32.06,5),(106.55,29.56,5),(108.94,34.34,5)),
    'TW':((121.56,25.03,55),(120.67,24.15,25),(120.30,22.63,20)),
    'KR':((126.98,37.57,58),(129.08,35.18,18),(126.71,37.46,12),(128.60,35.87,12)),
    'US':((-74.01,40.71,18),(-118.24,34.05,15),(-87.63,41.88,11),(-122.42,37.77,9),(-96.80,32.78,8),(-80.19,25.76,8),(-122.33,47.61,7),(-71.06,42.36,7),(-84.39,33.75,6),(-97.74,30.27,6),(-104.99,39.74,5)),
    'CA':((-79.38,43.65,36),(-73.57,45.50,24),(-123.12,49.28,20),(-114.07,51.05,10),(-75.70,45.42,10)),
    'GB':((-0.13,51.51,42),(-2.24,53.48,16),(-1.90,52.48,14),(-3.19,55.95,10),(-4.25,55.86,10),(-2.59,51.45,8)),
    'FR':((2.35,48.86,44),(4.84,45.76,16),(5.37,43.30,14),(1.44,43.60,10),(7.26,43.71,8),(-0.58,44.84,8)),
    'DE':((13.40,52.52,24),(11.58,48.14,18),(9.99,53.55,16),(6.96,50.94,16),(8.68,50.11,14),(9.18,48.78,12)),
    'IT':((12.50,41.90,30),(9.19,45.46,28),(14.27,40.85,14),(7.69,45.07,10),(11.26,43.77,9),(11.34,44.49,9)),
    'ES':((-3.70,40.42,34),(2.17,41.39,30),(-0.38,39.47,14),(-5.98,37.39,12),(-2.93,43.26,10)),
    'PT':((-9.14,38.72,62),(-8.61,41.15,38)),
    'NL':((4.90,52.37,48),(4.48,51.92,28),(5.12,52.09,24)),
    'BE':((4.35,50.85,55),(4.40,51.22,25),(3.72,51.05,20)),
    'CH':((8.54,47.37,45),(6.14,46.20,30),(7.45,46.95,25)),
    'AT':((16.37,48.21,62),(15.44,47.07,20),(13.05,47.80,18)),
    'SE':((18.07,59.33,55),(11.97,57.71,28),(13.00,55.61,17)),
    'NO':((10.75,59.91,58),(5.32,60.39,24),(10.39,63.43,18)),
    'DK':((12.57,55.68,65),(10.20,56.16,35)),
    'FI':((24.94,60.17,62),(23.76,61.50,22),(22.27,60.45,16)),
    'PL':((21.01,52.23,36),(19.94,50.06,22),(17.04,51.11,16),(16.93,52.41,14),(18.65,54.35,12)),
    'GR':((23.73,37.98,68),(22.94,40.64,32)),
    'TR':((28.98,41.01,52),(32.86,39.93,26),(27.14,38.42,22)),
    'RU':((37.62,55.76,48),(30.34,59.93,26),(82.93,55.01,10),(60.61,56.84,8),(49.12,55.79,8)),
    'UA':((30.52,50.45,48),(24.03,49.84,22),(30.72,46.48,16),(36.23,49.99,14)),
    'RO':((26.10,44.43,55),(23.62,46.77,25),(21.23,45.75,20)),
    'AU':((151.21,-33.87,36),(144.96,-37.81,32),(153.03,-27.47,16),(115.86,-31.95,10),(138.60,-34.93,6)),
    'NZ':((174.76,-36.85,55),(174.78,-41.29,28),(172.64,-43.53,17)),
    'BR':((-46.63,-23.55,38),(-43.17,-22.91,26),(-47.88,-15.79,14),(-43.94,-19.92,12),(-51.22,-30.03,10)),
    'MX':((-99.13,19.43,46),(-103.35,20.66,24),(-100.31,25.69,20),(-117.04,32.51,10)),
    'AR':((-58.38,-34.60,64),(-64.19,-31.42,20),(-60.65,-32.95,16)),
    'CO':((-74.07,4.71,48),(-75.56,6.25,28),(-76.53,3.45,24)),
    'CL':((-70.67,-33.45,72),(-71.62,-33.05,16),(-73.05,-36.83,12)),
    'IN':((72.88,19.08,26),(77.21,28.61,26),(77.59,12.97,18),(80.27,13.08,15),(88.36,22.57,15)),
    'ID':((106.85,-6.21,54),(112.75,-7.25,24),(107.62,-6.91,12),(115.22,-8.65,10)),
    'TH':((100.50,13.76,75),(98.99,18.79,25)),
    'VN':((106.70,10.78,52),(105.85,21.03,36),(108.20,16.05,12)),
    'PH':((120.98,14.60,72),(123.89,10.32,28)),
    'MY':((101.69,3.14,72),(100.33,5.41,28)),
    'ZA':((28.05,-26.20,50),(18.42,-33.92,32),(31.02,-29.86,18)),
    'EG':((31.24,30.04,72),(29.92,31.20,28)),
    'SA':((46.68,24.71,52),(39.19,21.49,32),(50.10,26.43,16)),
    'AE':((55.27,25.20,68),(54.37,24.45,32)),
    'IE':((-6.26,53.35,72),(-8.47,51.90,28)),
    'CZ':((14.44,50.08,72),(16.61,49.20,28)),
    'HU':((19.04,47.50,82),(21.63,47.53,18)),
}


def _pick_country_city(cc, uid):
    cities=COUNTRY_CITIES.get(cc)
    if not cities:return None
    total=sum(w for _,_,w in cities)
    u=(_hash_unit(uid,313)+1.0)*0.5*total
    acc=0.0
    for clo,cla,w in cities:
        acc+=w
        if u<=acc:
            return clo,cla
    return cities[0][0],cities[0][1]

def _hash_unit(text,salt):
    h=2166136261^salt
    for ch in text:
        h=((h^ord(ch))*16777619)&0xFFFFFFFF
    return (h/0xFFFFFFFF)*2.0-1.0

# Lightweight CJK -> readable ASCII callsign tokens so non-ASCII Chinese/Japanese
# station names show clearly on the 5x7 ASCII Cardputer LCD instead of "CN RADIO".
CJK_TOKENS=(
    ('中央人民广播电台','CNR'),('中国之声','CNR VOICE'),('经济之声','CNR BIZ'),('音乐之声','CNR MUSIC'),
    ('经典音乐','CLASSIC'),('北京','BEIJING'),('上海','SHANGHAI'),('广州','GUANGZHOU'),('广东','GUANGDONG'),
    ('深圳','SHENZHEN'),('香港','HK'),('澳门','MACAU'),('台北','TAIPEI'),('臺北','TAIPEI'),
    ('台湾','TAIWAN'),('臺灣','TAIWAN'),('成都','CHENGDU'),('四川','SICHUAN'),('重庆','CHONGQING'),
    ('杭州','HANGZHOU'),('浙江','ZHEJIANG'),('南京','NANJING'),('江苏','JIANGSU'),('苏州','SUZHOU'),
    ('武汉','WUHAN'),('湖北','HUBEI'),('天津','TIANJIN'),('西安','XIAN'),('陕西','SHAANXI'),
    ('青岛','QINGDAO'),('山东','SHANDONG'),('厦门','XIAMEN'),('福建','FUJIAN'),('长沙','CHANGSHA'),
    ('湖南','HUNAN'),('沈阳','SHENYANG'),('辽宁','LIAONING'),('哈尔滨','HARBIN'),('黑龙江','HLJ'),
    ('昆明','KUNMING'),('云南','YUNNAN'),('河南','HENAN'),('安徽','ANHUI'),('河北','HEBEI'),
    ('东京','TOKYO'),('東京','TOKYO'),('大阪','OSAKA'),('京都','KYOTO'),('北海道','HOKKAIDO'),
    ('新闻','NEWS'),('音乐','MUSIC'),('交通','TRAFFIC'),('经济','BIZ'),('经典','CLASSIC'),
    ('文艺','ARTS'),('体育','SPORTS'),('都市','CITY'),('流行','POP'),('爵士','JAZZ'),
    ('古典','CLASSICAL'),('故事','STORY'),('戏曲','OPERA'),('生活','LIFE'),('综合','MIX'),
    ('之声','VOICE'),('第一台','R1'),('第二台','R2'),('第三台','R3'),('第四台','R4'),('第五台','R5'),
    ('ラジオ','RADIO'),('广播','FM'),('电台','FM'),('電台','FM'),('頻道','CH'),('频道','CH'),
)

def _readable_label(s):
    raw=(s.get('name') or '').strip()
    ascii_only=re.sub(r'\s+',' ',''.join(c for c in raw if 32<=ord(c)<127)).strip()
    has_cjk=any(ord(c)>=0x2E80 for c in raw)
    letter_count=sum(c.isalpha() for c in ascii_only)
    if (not has_cjk and sum(c.isalnum() for c in ascii_only)>=4 or letter_count>=4) and ascii_only and ascii_only[0].isalnum() and not ascii_only.lower().startswith(('http','www')):
        return ascii_only[:24],True
    # Transliterate common CJK radio words + preserve any ASCII callsign/frequency
    tokens=[]
    for src,dst in CJK_TOKENS:
        if src in raw and dst not in tokens:
            tokens.append(dst)
            if len(tokens)>=3:break
    nums=re.findall(r'(?:FM|AM)?\s*\d+(?:\.\d+)?',ascii_only,flags=re.I)
    if nums and len(tokens)<3:
        tok=nums[0].replace(' ','').upper()
        if tok not in tokens:tokens.append(tok)
    if tokens:
        label=' '.join(tokens)[:24]
        return label,True
    disp=(s.get('displayName') or '').strip()
    disp_ascii=re.sub(r'\s+',' ',''.join(c for c in disp if 32<=ord(c)<127)).strip()
    if len(disp_ascii)>=3:
        return disp_ascii[:24],False
    cc=(s.get('countryCode') or 'WORLD')[:2].upper()
    return f'{cc} RADIO',False

def _load_curated_presets():
    root=catalog.ROOT
    out=[];seen=set()
    cat_path=root/'assets/catalog.json'
    if cat_path.exists():
        try:
            for s in json.loads(cat_path.read_text()).get('stations',[]):
                if s.get('id') and s['id'] not in seen and s.get('urls'):
                    seen.add(s['id']);out.append(s)
        except Exception:pass
    banks_path=root/'assets/preset-banks.json'
    if banks_path.exists():
        try:
            for bank in json.loads(banks_path.read_text()):
                seen.update(entry['id'] for entry in bank['stations'])
        except Exception:pass
    return out,seen

CURATED_STATIONS,CURATED_IDS=_load_curated_presets()

def _genre_bucket(genre):
    g=(genre or '').casefold()
    if any(k in g for k in ('electro','dance','house','techno','trance','edm','ambient','chill','lofi','lo-fi','synth','club','dubstep','dnb','drum')):
        return 1
    if any(k in g for k in ('jazz','blues','soul','funk','r&b','rnb','lounge','swing','bossa')):
        return 2
    if any(k in g for k in ('rock','metal','punk','indie','alt','grunge','guitar')):
        return 3
    if any(k in g for k in ('classic','opera','symphon','piano','acoustic','folk','world','baroque','orchestr')):
        return 4
    if any(k in g for k in ('news','talk','sport','public','info','business','culture','podcast')):
        return 5
    return 0


class Store:
    def __init__(self,data):
        self.lock=threading.Lock();self.data=data;self.health={};self.failed={};self.checks={};self.pending=set();self.probes=concurrent.futures.ThreadPoolExecutor(max_workers=2)
        self._refresh_lock=threading.Lock()
        self._web_lock=threading.Lock()
        self._route_revision=0
        self._geo_index=self._build_geo_index(data)
        self._positions_by_url=self._build_station_positions(self._geo_index)
    def _web_index(self):
        # Indexing the directory should not hold up device reports or SSE snapshots.
        with self._web_lock:
            with self.lock:
                source=self._geo_index
                revision=self._route_revision
                catalog_stations=self.data['stations']
            if getattr(self,'_web_source',None) is source and self._web_revision==revision:
                return self._web_entries, self._web_points
            positions = {s['id']: (lo, la, exact) for s, lo, la, *_, exact, rank in source}
            stations = {s['id']: s for s, *_ in source}
            stations.update((s['id'], s) for s in catalog_stations)
            entries = {}
            points = []
            for uid, station in stations.items():
                position = positions.get(uid)
                city = station.get('city', '')
                city_hints = []
                if position:
                    lo,la,_ = position
                    cc = station.get('countryCode')
                    city_hints = [key for key,x,y,country in CITY_HINTS
                                  if (country is None or country==cc)
                                  and abs(x-lo)<.18 and abs(y-la)<.18]
                    if not city and city_hints:city=city_hints[0].title()
                item = dict(id=uid, name=station['name'], deviceName=_readable_label(station)[0], city=city,
                            country=station.get('country', ''), cc=station.get('countryCode', ''),
                            genre=station.get('genre', ''), bitrate=station.get('bitrate', 128),
                            urls=station.get('urls', [])[:3])
                if position:
                    lo, la, exact = position
                    item.update(lon=round(lo, 3), lat=round(la, 3), approximate=not exact)
                    points.append([uid, item['lon'], item['lat'], _genre_bucket(item['genre'])])
                item['timezone'] = station_timezone(station)
                text = {key: str(item[key]).casefold() for key in ('name', 'city', 'genre', 'country', 'cc')}
                text['all'] = ' '.join((*text.values(),*city_hints))
                entries[uid] = (item, text)
            self._web_entries, self._web_points = entries, {'points': points, 'total': len(entries)}
            self._web_source, self._web_revision = source, revision
            return entries, self._web_points

    def web_search(self, query, city, genre, offset):
        entries, _ = self._web_index()
        translations={'爵士':'jazz','古典':'classical','新闻':'news','新聞':'news','摇滚':'rock',
                      '搖滾':'rock','流行':'pop','电子':'electronic','電子':'electronic','氛围':'ambient'}
        terms = [(term,translations.get(term,term)) for term in query.casefold().split()]
        city, genre = city.casefold().strip(), genre.casefold().strip()
        matches = [item for item, text in entries.values()
                   if city in text['city'] and genre in text['genre']
                   and all(term in text['all'] or alias in text['all'] for term,alias in terms)]
        return {'total': len(matches), 'stations': matches[offset:offset+24]}

    def web_viewport(self, longitude, latitude, radius_deg=12.0, limit=320):
        a=math.radians(latitude);sa,ca=math.sin(a),math.cos(a);lo0=math.radians(longitude)
        rad=max(0.4,min(55.0,float(radius_deg)))
        front=math.cos(math.radians(rad))
        lim=max(1,min(400,int(limit)))
        now=time.monotonic()
        with self.lock:
            geo_index=list(self._geo_index)
            failed=dict(self.failed)
        entries,_=self._web_index()
        visible=[]
        for s,lo,la,sl,cl,lr,exact,qrank in geo_index:
            dot=sl*sa+cl*ca*math.cos(lr-lo0)
            if dot<front:continue
            urls=s.get('urls',[])
            bad=1 if (urls and all(failed.get(u,0)>now for u in urls[:2])) else 0
            visible.append((bad,-dot,qrank,s['id'],s,lo,la))
        total=len(visible)
        visible.sort(key=lambda item:(item[0],item[1],item[2],item[3]))
        out=[]
        for _,_,_,uid,s,lo,la in visible[:lim]:
            entry=entries.get(uid)
            info=entry[0] if entry else None
            label=info['name'] if info else s.get('name','')
            genre=s.get('genre') or ''
            out.append({
                'id':uid,
                'n':_readable_label(s)[0],
                'name':label,
                'city':info['city'] if info else '',
                'country':s.get('country',''),
                'cc':(s.get('countryCode') or '??')[:2].upper(),
                'g':(genre or 'RADIO')[:18].upper(),
                'b':_genre_bucket(genre),
                'lo':round(lo,3),
                'la':round(la,3),
                'br':int(s.get('bitrate',128)),
                'u':s.get('urls',[])[:2],
            })
        return {'total':total,'stations':out}

    @staticmethod
    def _build_geo_index(data):
        stations=list(data.get('stations',[]))
        # When running against the real global catalog, merge our 108 verified presets
        # into the geo index so major world hubs always showcase reliable, crisp stations.
        if len(stations)>=100 and CURATED_STATIONS:
            existing={s.get('id') for s in stations}
            for ps in CURATED_STATIONS:
                if ps['id'] not in existing:
                    stations.append(ps)
        idx=[]
        for s in stations:
            cc=(s.get('countryCode') or '').upper()
            uid=s.get('id','')
            if s.get('hasGeo'):
                lo,la,exact=float(s['longitude']),float(s['latitude']),True
            else:
                lo=la=None;exact=False
                hay=(s.get('name','')+' '+s.get('genre','')+' '+s.get('homepage','')).casefold()
                for kw,clo,cla,req_cc in CITY_HINTS:
                    if (req_cc is None or req_cc==cc) and kw in hay:
                        lo=clo+_hash_unit(uid,17)*0.045
                        la=cla+_hash_unit(uid,53)*0.035
                        break
                if lo is None:
                    city_xy=_pick_country_city(cc,uid)
                    if city_xy is not None:
                        clo,cla=city_xy
                        lo=clo+_hash_unit(uid,101)*0.055
                        la=cla+_hash_unit(uid,211)*0.045
                    else:
                        base=COUNTRY_COORDS.get(cc)
                        if not base:continue
                        clo,cla,spread=base
                        tight=min(spread,0.35)
                        lo=clo+_hash_unit(uid,101)*tight
                        la=cla+_hash_unit(uid,211)*tight*0.75
                lo=((lo+180.0)%360.0)-180.0
                la=max(-78.0,min(78.0,la))
            la_r=math.radians(la);lo_r=math.radians(lo)
            has_https=any(u.startswith('https://') for u in s.get('urls',[]))
            br=int(s.get('bitrate',0))
            label,good_label=_readable_label(s)
            is_curated=uid in CURATED_IDS
            # Tier -1: verified curated preset; 0: clean 6-22 char label; 1: good label; 2: fallback
            name_tier=-1 if is_curated else (0 if (good_label and 6<=len(label)<=22) else 1 if good_label else 2)
            qrank=(name_tier,0 if has_https else 1,0 if exact else 1,0 if 48<=br<=128 else 1,abs(len(label)-14))
            idx.append((s,lo,la,math.sin(la_r),math.cos(la_r),lo_r,exact,qrank))
        return idx
    def mark_bad_url(self,url,ttl=600):
        with self.lock:
            self.failed[url]=time.monotonic()+ttl
    def _is_downranked(self,s,now):
        urls=s.get('urls',[])
        return bool(urls) and all(self.failed.get(u,0)>now for u in urls[:2])
    def device_random(self):
        now=time.monotonic()
        with self.lock:
            geo_index=list(self._geo_index)
            failed=dict(self.failed)
        good=[e for e in geo_index if e[7][0]<=0 and e[7][1]==0 and not (e[0].get('urls') and all(failed.get(u,0)>now for u in e[0]['urls'][:2]))]
        pool=good or geo_index
        if not pool:return {'station':None}
        # Weight toward diverse curated & clean global stations
        curated=[e for e in pool if e[7][0]==-1]
        if curated and random.random()<0.45:
            pick=random.choice(curated)
        else:
            pick=random.choice(pool)
        s,lo,la=pick[0],pick[1],pick[2]
        return {'station':self._compact(s,lo,la,1)}
    def snapshot(self):
        with self.lock:return copy.deepcopy(self.data)
    def station(self,uid):
        with self.lock:
            return next((copy.deepcopy(s) for s in self.data['stations'] if s['id']==uid),None)
    def refresh(self,path=None):
        with self._refresh_lock:
            fresh=large_catalog.fetch()
            if not fresh.get('stations'):raise catalog.SourceError('empty global directory')
            with self.lock:
                old={s['id']:s for s in self.data['stations']}
            for station in fresh['stations']:
                if station['id'] in old:
                    station['urls']=list(dict.fromkeys(station['urls']+old[station['id']]['urls']))[:3]
            index=self._build_geo_index(fresh)
            positions=self._build_station_positions(index)
            if path is not None:
                tmp=path.with_suffix('.tmp')
                try:
                    tmp.write_text(json.dumps(fresh,ensure_ascii=False,separators=(',',':')),encoding='utf-8')
                    tmp.replace(path)
                finally:
                    tmp.unlink(missing_ok=True)
            with self.lock:
                self.data=fresh
                self._geo_index=index
                self._positions_by_url=positions
            return fresh
    @staticmethod
    def _build_station_positions(index):
        positions={}
        for station,lon,lat,*_ in index:
            point=dict(id=station['id'],lon=round(lon,3),lat=round(lat,3))
            for route in station.get('urls',[]):
                positions.setdefault(route,point)
        return positions

    def station_position(self,url):
        return self._positions_by_url.get(url)

    def station_name(self,url):
        with self.lock:
            return next((s['name'] for s in self.data['stations'] if url in s.get('urls',[])),'')

    def check_station(self,station):
        ok=False
        for url in station['urls'][:2]:
            response=None
            try:
                response,_,_,_=catalog.verified_stream(url,3)
                ok=True;break
            except Exception:pass
            finally:
                if response:response.close()
        with self.lock:
            self.checks[station['id']]={'ok':ok,'expires':time.monotonic()+(900 if ok else 120)}
            self.pending.discard(station['id'])
    def device_search(self,query='',offset=0,limit=12,*,full_names=False):
        q=query.strip().casefold()
        with self.lock:
            all_stations=self.data['stations']
            if q:
                terms=q.split()
                matches=[s for s in all_stations if all(
                    t in (s.get('name','')+' '+s.get('country','')+' '+s.get('countryCode','')+' '+s.get('genre','')).casefold()
                    for t in terms)]
            else:
                matches=list(all_stations)
            matches.sort(key=lambda s:(
                not any(u.startswith('https://') for u in s.get('urls',[])),
                not s.get('hasGeo',False),
                not (48<=s.get('bitrate',0)<=128),
                len(s.get('name',''))
            ))
            total=len(matches)
            page=matches[offset:offset+limit]
            stations=[self._compact(s) for s in page]
            if full_names:
                for item,station in zip(stations,page):item['name']=station.get('name') or item['n']
            return {'total':total,'offset':offset,'stations':stations}
    def device_region(self,longitude,latitude,offset=0,limit=24,zoom=None):
        a=math.radians(latitude);sa,ca=math.sin(a),math.cos(a);lo0=math.radians(longitude)
        now=time.monotonic()
        with self.lock:
            geo_index=list(self._geo_index)
            failed=dict(self.failed)
        def is_bad(s):
            urls=s.get('urls',[])
            return 1 if (urls and all(failed.get(u,0)>now for u in urls[:2])) else 0
        if zoom is None:
            scored=[]
            for s,lo,la,sl,cl,lr,exact,qrank in geo_index:
                dot=sl*sa+cl*ca*math.cos(lr-lo0)
                scored.append((-dot,s['id'],s,lo,la))
            scored.sort(key=lambda item:(item[0],item[1]))
            total=len(scored)
            page=scored[offset:offset+limit]
            return {'total':total,'inView':total,'offset':offset,
                    'stations':[self._compact(s,lo,la,1) for _,_,s,lo,la in page]}
        z=max(0,min(7,int(zoom)))
        cone=(78,72,50,30,16,8,4,2)[z]
        front=math.cos(math.radians(cone))
        radius=[39,60,100,160,256,410,656,1050][z]
        cell_px=[16,14,12,10,9,8,7,6][z]
        visible=[]
        for s,lo,la,sl,cl,lr,exact,qrank in geo_index:
            dl=lr-lo0;cd=math.cos(dl);sd=math.sin(dl)
            cz=cl*cd
            pz=sl*sa+cz*ca
            if pz<front:continue
            px=cl*sd*radius
            py=-(sl*ca-cz*sa)*radius
            visible.append((px*px+py*py,px,py,(is_bad(s),)+qrank,s,lo,la))
        in_view=len(visible)
        cells={}
        for dist2,px,py,qrank,s,lo,la in visible:
            key=(int((px+67)//cell_px),int((py+67)//cell_px))
            cells.setdefault(key,[]).append((qrank,dist2,s['id'],s,lo,la))
        for bucket in cells.values():
            bucket.sort(key=lambda item:(item[0],item[1],item[2]))
        # Balance real city-hub density with spatial spread so major radio metropolises
        # (Tokyo, Osaka, London, Paris, Beijing, Shanghai) surface first instead of isolated
        # 1-station outliers glued to the outer rim of the visibility cone.
        pending={key:math.inf for key in cells}
        hub_keys=[]
        if pending:
            center_scale=(radius*0.42)**2
            key=max(pending,key=lambda k:(
                (1.0+0.55*math.log1p(len(cells[k])))/(1.0+cells[k][0][1]/max(center_scale,1.0)),
                len(cells[k]),
                k,
            ))
            while pending:
                hub_keys.append(key)
                del pending[key]
                for other in pending:
                    distance=(other[0]-key[0])**2+(other[1]-key[1])**2
                    pending[other]=min(pending[other],distance)
                if pending:
                    key=max(pending,key=lambda k:(
                        min(math.sqrt(pending[k]),4.5)*(1.0+1.1*math.log1p(len(cells[k])))/(1.0+0.35*cells[k][0][1]/max(center_scale*2.5,1.0)),
                        len(cells[k]),
                        k,
                    ))
        ordered=[]
        for level in range(max(map(len,cells.values()),default=0)):
            for key in hub_keys:
                bucket=cells[key]
                if level<len(bucket):
                    _,_,_,s,lo,la=bucket[level]
                    ordered.append((s,lo,la,len(bucket) if level==0 else 1))
            if len(ordered)>=offset+limit:break
            hub_keys=[key for key in hub_keys if len(cells[key])>level+1]
        page=ordered[offset:offset+limit]
        return {'total':in_view,'inView':in_view,'offset':offset,'zoom':z,
                'stations':[self._compact(s,lo,la,c) for s,lo,la,c in page]}
    @staticmethod
    def _compact(s,lo=None,la=None,cluster=1):
        label,_=_readable_label(s)
        lon_v=float(s.get('longitude',0)) if lo is None else float(lo)
        lat_v=float(s.get('latitude',0)) if la is None else float(la)
        has_g=1 if (lo is not None or s.get('hasGeo')) else 0
        return {
            'id':s['id'],
            'n':label,
            'cc':(s.get('countryCode') or '??')[:2].upper(),
            'g':(s.get('genre') or 'RADIO')[:12].upper(),
            'lo':round(lon_v,3),
            'la':round(lat_v,3),
            'geo':has_g,
            'br':int(s.get('bitrate',128)),
            'c':int(cluster),
            'u':s.get('urls',[])[:2],
        }
    def explore(self,query='',offset=0,longitude=0,latitude=0,zoom=None,verify=False):
        with self.lock:
            all_stations=self.data['stations'];now=time.monotonic()
            checks={uid:c for uid,c in self.checks.items() if c['expires']>now}
            matches=[s for s in all_stations if query.casefold() in (s['name']+' '+s['country']+' '+s['genre']).casefold() and checks.get(s['id'],{}).get('ok',True)]
            radius=[39,60,100,160,256,410,656,1050][zoom or 0]
            a,b=map(math.radians,(latitude,longitude));sa,ca=math.sin(a),math.cos(a)
            def projection(s):
                c,d=map(math.radians,(s['latitude'],s['longitude']-longitude))
                z=math.cos(c)*math.cos(d);y=math.sin(c)*ca-z*sa
                return math.cos(c)*math.sin(d)*radius,-y*radius,math.sin(c)*sa+z*ca
            def distance(s):return projection(s)[2] if s['hasGeo'] else -2
            mapped=sum(s['hasGeo'] for s in matches);bins=[0]*648
            for s in matches:
                if s['hasGeo']:
                    x=min(35,int((s['longitude']+180)/10));y=min(17,int((s['latitude']+90)/10));bins[y*36+x]+=1
            if zoom is not None and not query:
                matches=[s for s in matches if s['hasGeo'] and (lambda p:p[2]>0 and -67<=p[0]<=67 and -67<=p[1]<=67)(projection(s))]
            matches.sort(key=lambda s:(not checks.get(s['id'],{}).get('ok',False),-distance(s),s['id']))
            closest=min(matches,key=lambda s:-distance(s),default=None) if zoom is not None and not query else None
            # Round-robin screen cells: spread candidates across the view before filling dense cities.
            if zoom is not None and not query:
                cells={}
                for station in matches:
                    x,y,_=projection(station);cells.setdefault((int((x+67)//22),int((y+67)//22)),[]).append(station)
                matches=[]
                while cells:
                    for key in list(cells):
                        matches.append(cells[key].pop(0))
                        if not cells[key]:del cells[key]
            if closest:
                matches.remove(closest);matches.insert(0,closest)
            page=matches[offset:offset+24]
            selected=copy.deepcopy(page)
            for station in selected:
                station['timezone']=station_timezone(station)
                check=checks.get(station['id']);station['availability']='verified' if check and check['ok'] else 'candidate'
            if verify:
                for station in selected:
                    uid=station['id']
                    if uid not in checks and uid not in self.pending and len(self.pending)<8:
                        self.pending.add(uid);self.probes.submit(self.check_station,station)
            return dict(version=5,stations=selected,total=len(all_stations),matched=len(matches),offset=offset,
                        mapped=mapped,density=bins,verified=sum(s['availability']=='verified' for s in selected),
                        checking=sum(s['id'] in self.pending for s in selected),fetchedAt=self.data.get('fetchedAt'))
    def set_health(self,uid,**values):
        with self.lock:self.health.setdefault(uid,{}).update(values)
    def promote(self,uid,url):
        with self.lock:
            self.failed.pop(url,None)
            self.checks[uid]={'ok':True,'expires':time.monotonic()+900}
            for station in self.data['stations']:
                if station['id']==uid:station['urls']=list(dict.fromkeys([url]+station['urls']))[:3]
            self._route_revision+=1
    def status(self,uid):
        with self.lock:return dict(self.health.get(uid,{'state':'idle'}))
    def routes(self,station):
        urls=station['urls'][:3]
        with self.lock:
            ready=[u for u in urls if self.failed.get(u,0)<time.monotonic()]
        # All failed: an explicit new play is still allowed to retry once.
        return ready or urls
    def failed_route(self,uid,url,reason):
        with self.lock:
            self.failed[url]=time.monotonic()+60
            h=self.health.setdefault(uid,{})
            h.update(state='switching',reason=str(reason)[:180],failures=h.get('failures',0)+1)

def stream(store,station,allow_private=False,on_format=None):
    uid=station['id'];last='no routes';received=0
    routes=store.routes(station);refreshed=False;codec=None
    for attempt,url in enumerate(routes):
        response=None
        try:
            store.set_health(uid,state='connecting',route=attempt+1,routeCount=len(routes))
            response,parser,prefix,bitrate=catalog.verified_stream(url,10,allow_private)
            if codec and parser.codec!=codec:
                raise catalog.SourceError('audio format changed during relay')
            if not codec:
                codec=parser.codec
                if on_format:on_format(codec)
            # Independent read timeout after the slower DNS/TLS/header phase.
            try:response.fp.raw._sock.settimeout(12)
            except AttributeError:pass
            store.promote(uid,url)
            store.set_health(uid,state='receiving',source=url,bitrate=bitrate,codec=codec,readTimeoutSeconds=12)
            received+=len(prefix);store.set_health(uid,bytes=received)
            yield prefix
            while True:
                raw=response.read1(4096)
                if not raw:raise catalog.SourceError('live stream disconnected')
                audio=parser.feed(raw)
                if audio:
                    received+=len(audio);store.set_health(uid,bytes=received)
                    yield audio
        except Exception as exc:
            last=str(exc);store.failed_route(uid,url,last)
            if attempt==len(routes)-1 and not refreshed and not allow_private:
                refreshed=True
                store.set_health(uid,state='switching',reason='Refreshing station URLs from directory')
                try:
                    latest=catalog.refreshed_routes(station)
                    for u in latest:
                        if u not in routes and len(routes)<6:routes.append(u)
                except Exception:pass
        finally:
            if response:response.close()
    store.set_health(uid,state='error',reason=last)
    raise catalog.SourceError('all compatible routes failed')

class _FrameAligner:
    """Buffers trailing incomplete MP3/ADTS frames so upstream drops never emit
    truncated half-frames before a silent reconnect splices the next frame."""
    def __init__(self,codec):
        self.codec=codec
        self.buf=bytearray()
    def reset(self):
        self.buf.clear()
    def feed(self,data):
        if not data:return b''
        self.buf.extend(data)
        pos=0;n=len(self.buf)
        parse=catalog.adts_header if self.codec=='AAC' else catalog.mp3_header
        min_hdr=7 if self.codec=='AAC' else 4
        out=bytearray()
        while pos+min_hdr<=n:
            h=parse(self.buf,pos)
            if h is None:
                pos+=1
                continue
            flen=h[0]
            if pos+flen>n:
                break
            out.extend(self.buf[pos:pos+flen])
            pos+=flen
        if out:
            del self.buf[:pos]
            return bytes(out)
        if pos>0:
            # Trim confirmed non-sync junk before an incomplete frame or tail
            del self.buf[:pos]
        if len(self.buf)>8192:
            raw=bytes(self.buf);self.buf.clear();return raw
        return b''


EQ_MODES=('FLAT','VOICE','WARM')
SLEEP_MINUTES=(0,15,30,45,60)
POLL_LIMIT=511
DEVICE_STATUS_TTL=48


def _json_bytes(data):
    return json.dumps(data,ensure_ascii=False,separators=(',',':')).encode('utf-8')


def _text(value,limit):
    return isinstance(value,str) and len(value)<=limit and all(c.isprintable() for c in value)


def _integer(value,low,high):
    return type(value) is int and low<=value<=high


def _tune_url(value):
    return catalog.valid_url(value) and _text(value,383) and not any(c.isspace() for c in value)


def _coordinates(data):
    return (type(data.get('lon')) in (int,float) and -180<=data['lon']<=180
            and type(data.get('lat')) in (int,float) and -90<=data['lat']<=90
            and _integer(data.get('zoom'),0,7))


def _preset(slot, data=None):
    data={} if data is None else data
    url=data.get('url','')
    occupied=data.get('occupied',bool(url))
    if (not _integer(slot,1,9) or type(occupied) is not bool
            or (occupied and not _tune_url(url))):
        raise ValueError('Invalid preset')
    if not occupied:
        return dict(slot=slot,occupied=False,id='',name='',country='',url='',bitrate=0)
    for field,limit in (('id',128),('name',120),('country',40)):
        if not _text(data.get(field,''),limit):
            raise ValueError('Invalid preset metadata')
    bitrate=data.get('bitrate',0)
    if not _integer(bitrate,0,320):raise ValueError('Invalid preset bitrate')
    return dict(slot=slot,occupied=True,id=data.get('id',''),name=data.get('name',''),
                country=data.get('country',''),url=url,bitrate=bitrate)


class EventStream:
    def __init__(self):
        self.changed=threading.Condition()
        self.subscribers=set()
        self.closed=False

    def publish(self,*events):
        pending=dict.fromkeys(events)
        with self.changed:
            for subscriber in self.subscribers:
                subscriber.pending.update(pending)
            self.changed.notify_all()


class EventSubscriber:
    def __init__(self):
        self.pending={}


class NowPlayingState:
    def __init__(self, publish=None, presets_path=None):
        self.lock=threading.Lock()
        self.history=collections.deque(maxlen=100)
        self.commands=collections.deque(maxlen=16)
        self.seq=0
        self.device={}
        self.device_seen_at=0
        self.publish=publish or (lambda *events:None)
        self.presets_path=presets_path
        self.slots={slot:_preset(slot) for slot in range(1,10)}
        self.presets_rev=0
        if presets_path is not None:
            try:
                saved=json.loads(presets_path.read_text(encoding='utf-8'))
                updates=self._preset_rows(saved['slots'] if 'slots' in saved else saved['presets'])
                revision=saved.get('rev',0)
                if type(revision) is not int or revision<0:raise ValueError('Invalid preset revision')
            except (OSError,ValueError,TypeError,KeyError,RecursionError):
                pass
            else:
                self.slots.update(updates)
                self.presets_rev=revision
        self.current=dict(title='',station='',url='',updatedAt=0)
        self.active=None
        self.relay_generation=0
        self.tune_names={}
        self.relay_health=None

    def begin(self,url,station,health=None,*,generation=None):
        token=object()
        with self.lock:
            # A stopped relay can finish its upstream handshake after ADV has moved on.
            if generation is not None and generation!=self.relay_generation:return token
            # A fallback relay URL still gets its catalog label when the device
            # reports a different source from a previous tune.
            if self.device.get('url')==url and self.device.get('station'):
                station=self.device['station']
            station=self.tune_names.get(url) or station
            self.active=token
            self.relay_health=health
            if self.current['url']!=url or self.current['station']!=station:
                self.current=dict(title='',station=station,url=url,updatedAt=int(time.time()))
        self.publish('state')
        return token

    def title(self,token,title):
        with self.lock:
            if token is not self.active or title==self.current['title']:return
            ts=int(time.time())
            self.current.update(title=title,updatedAt=ts)
            if title:
                self.history.appendleft(dict(ts=ts,station=self.current['station'],
                                             url=self.current['url'],title=title))
        if title:self.publish('state','history')
        else:self.publish('state')

    def now(self):
        with self.lock:
            packet = dict(self.current,device=dict(self.device),deviceSeenAt=self.device_seen_at)
            if self.device.get('playing') is False:packet['title']=''
            health = self.relay_health
        return dict(packet, relay=health() if health else None)

    def tracks(self):
        with self.lock:return {'items':list(self.history)}

    def clear(self):
        with self.lock:self.history.clear()
        self.publish('state','history')

    def report(self,data):
        validators={
            'playing':lambda v:type(v) is bool,
            'lon':lambda v:type(v) in (int,float) and -180<=v<=180,
            'lat':lambda v:type(v) in (int,float) and -90<=v<=90,
            'zoom':lambda v:_integer(v,0,7),
            'bufPct':lambda v:_integer(v,0,100),
            'sd':lambda v:type(v) is bool,
            'rssi':lambda v:_integer(v,-120,0),
            'view':lambda v:_integer(v,0,5),
            'station':lambda v:_text(v,120),
            'url':lambda v:v=='' or _tune_url(v),
            'vol':lambda v:_integer(v,0,100),
            'muted':lambda v:type(v) is bool,
            'eq':lambda v:v in EQ_MODES or _integer(v,0,2),
            'sleepMin':lambda v:_integer(v,0,60),
            'rec':lambda v:type(v) is bool,
            'theme':lambda v:_text(v,32) or _integer(v,0,255),
            'presets':lambda v:isinstance(v,list) and len(v)==9 and all(
                slot is None or _text(slot,23) for slot in v),
            'buffered':lambda v:_integer(v,0,2**32-1),
            'capacity':lambda v:_integer(v,0,2**32-1),
            'underruns':lambda v:_integer(v,0,2**32-1),
            'reconnects':lambda v:_integer(v,0,2**32-1),
        }
        if not data or any(k not in validators or not validators[k](v) for k,v in data.items()):
            raise ValueError('Invalid device state')
        with self.lock:
            previous_url=self.device.get('url')
            was_playing=self.device.get('playing')
            self.device.update(data)
            self.device_seen_at=int(time.time())
            if data.get('playing') is False and was_playing is not False:
                self.relay_generation+=1
                self.active=None
                self.relay_health=None
                if self.current['title']:self.current.update(title='',updatedAt=self.device_seen_at)
            url=self.device.get('url')
            station=self.device.get('station')
            if self.device.get('playing') and url and url!=previous_url and url!=self.current['url']:
                self.active=None
                self.current=dict(title='',station=station or '',url=url,updatedAt=int(time.time()))
            elif url==self.current['url'] and station:
                self.current['station']=station
        self.publish('state')

    @staticmethod
    def _preset_rows(rows):
        if not isinstance(rows,list) or len(rows)>9:
            raise ValueError('Expected up to nine preset slots')
        updates={}
        for row in rows:
            if not isinstance(row,dict):raise ValueError('Invalid preset')
            preset=_preset(row.get('slot'),row)
            slot=preset['slot']
            if slot in updates:raise ValueError('Duplicate preset slot')
            updates[slot]=preset
        return updates

    def _preset_snapshot(self):
        return {'slots':list(self.slots.values()),'rev':self.presets_rev}

    def presets(self):
        with self.lock:return self._preset_snapshot()

    def _commit_presets(self,slots):
        if slots==self.slots:return False
        self.slots=slots
        self.presets_rev+=1
        self._save_presets()
        return True

    def _save_presets(self):
        if self.presets_path is None:return
        tmp=None
        try:
            with tempfile.NamedTemporaryFile(dir=self.presets_path.parent,delete=False) as file:
                tmp=pathlib.Path(file.name)
                file.write(_json_bytes(self._preset_snapshot()))
            tmp.replace(self.presets_path)
        except OSError:
            pass
        finally:
            if tmp is not None:
                try:tmp.unlink(missing_ok=True)
                except OSError:pass

    def update_presets(self,data):
        if set(data) in ({'presets'},{'slots'}):
            updates=self._preset_rows(next(iter(data.values())))
            replace=True
        else:
            preset=_preset(data.get('slot'),data)
            updates={preset['slot']:preset}
            replace=False
        with self.lock:
            slots={slot:_preset(slot) for slot in range(1,10)} if replace else self.slots.copy()
            slots.update(updates)
            changed=self._commit_presets(slots)
            snapshot=self._preset_snapshot()
        if changed:self.publish('state','presets')
        return snapshot

    def submit(self,data):
        cmd=data.get('cmd')
        if not isinstance(cmd,str):raise ValueError('Invalid command')
        fields=set(data)-{'cmd'}
        preset=None
        if cmd in ('tune','save_preset'):
            tune_fields={'url','name','country','bitrate'}
            if cmd=='save_preset':tune_fields.add('slot')
            valid=(fields<=tune_fields and _tune_url(data.get('url'))
                   and _text(data.get('name',''),120) and _text(data.get('country',''),40)
                   and _integer(data.get('bitrate',0),0,320))
            if cmd=='save_preset' and valid:
                preset=_preset(data.get('slot'),data)
        elif cmd=='clear_preset':
            valid=fields=={'slot'} and _integer(data['slot'],1,9)
            if valid:preset=_preset(data['slot'])
        elif cmd=='focus':
            valid=fields=={'lon','lat','zoom'} and _coordinates(data)
        elif cmd=='volume':
            valid=fields=={'value'} and _integer(data['value'],-1,100)
        elif cmd=='eq':
            valid=fields=={'value'} and data['value'] in EQ_MODES
        elif cmd=='sleep':
            valid=fields=={'value'} and type(data['value']) is int and data['value'] in SLEEP_MINUTES
        elif cmd in ('mute','rec'):
            valid=not fields or (fields=={'value'} and type(data['value']) is bool)
        else:
            valid=cmd in ('stop','random') and not fields
            if cmd in ('presetSave','presetRecall','presetClear','preset','theme'):
                low, high = (-1, 3) if cmd=='theme' else (1, 9)
                valid=fields=={'value'} and _integer(data['value'],low,high)
        if not valid:raise ValueError('Invalid command fields')
        with self.lock:
            seq=self.seq+1
            if len(_json_bytes({'seq':seq,'cmd':data,'title':''}))>POLL_LIMIT:
                raise ValueError('Command exceeds device packet limit')
            self.seq=seq
            self.commands.append((seq,data))
            if cmd=='tune':
                self.tune_names={data['url']:data.get('name','')}
            changed=preset is not None and self._commit_presets({**self.slots,preset['slot']:preset})
        if changed:self.publish('state','presets')
        else:self.publish('state')
        return seq

    def poll(self,since,*,init=False):
        with self.lock:
            title='' if self.device.get('playing') is False else self.current['title']
            if init:
                packet=dict(seq=self.seq,cmd=None,title=title)
            elif since<self.seq:
                # Deliver queued commands strictly in FIFO order so rapid clicks never drop actions.
                nxt=next(((s,c) for s,c in self.commands if s>since),None)
                if nxt is not None:
                    packet=dict(seq=nxt[0],cmd=nxt[1],title=title)
                else:
                    packet=dict(seq=self.seq,cmd=None,title=title)
            else:
                packet=dict(seq=self.seq,cmd=None,title=title)
        budget=POLL_LIMIT-len(_json_bytes(dict(packet,title='')))
        title=packet['title']
        while title and len(_json_bytes(title))-2>budget:title=title[:-1]
        return dict(packet,title=title)


class BufferedRelay:
    """Server-side buffered audio relay for constrained clients (e.g. Cardputer ADV).

    Keeps a large in-memory FIFO (default 512 KiB: ~87 s @ 48 kbps, ~32 s @ 128 kbps)
    and silently reconnects upstream on clean frame boundaries if the public broadcaster
    drops, shielding the ESP32-S3 from TLS RAM pressure and cross-border TCP jitter.
    """
    def __init__(self,url,allow_private=False,buffer_bytes=512*1024,transcode_kbps=0,
                 *,metadata=None,station='',hls=False):
        self.url=url
        self.metadata=metadata
        self.station=station
        self.hls=hls
        self._metadata_token=None
        self._relay_generation=metadata.relay_generation if metadata is not None else None
        self.allow_private=allow_private
        self.buffer_bytes=max(32*1024,int(buffer_bytes))
        self.transcode_kbps=max(0,int(transcode_kbps))
        self._lock=threading.Lock()
        self._cond=threading.Condition(self._lock)
        self._chunks=collections.deque()
        self._queued=0
        self.reconnects=0
        self._stop=threading.Event()
        self._ready=threading.Event()
        self._done=False
        self.error=None
        self.content_type='audio/mpeg'
        self.bitrate=128
        self._proc=None
        self._thread=threading.Thread(target=self._run,daemon=True)

    def start(self,wait_timeout=12.0):
        self._thread.start()
        self._ready.wait(wait_timeout)
        if not self._ready.is_set():
            self.close()
            raise catalog.SourceError('relay upstream timed out before audio frames arrived')
        if self.error and self._queued==0:
            self.close()
            raise catalog.SourceError(self.error)
        return self.content_type,self.bitrate

    def _push(self,data):
        if not data:return
        with self._cond:
            while self._queued>=self.buffer_bytes and not self._stop.is_set():
                self._cond.wait(timeout=0.1)
            if self._stop.is_set():return
            self._chunks.append(data)
            self._queued+=len(data)
            self._cond.notify_all()

    def health(self):
        with self._cond:
            return dict(buffered=self._queued, capacity=self.buffer_bytes,
                        bitrate=self.bitrate, reconnects=self.reconnects,
                        state='closed' if self._done or self._stop.is_set() else 'streaming')

    def _register_metadata(self,parser=None):
        if self.metadata is None or self._stop.is_set():return
        if self._metadata_token is None:
            self._metadata_token=self.metadata.begin(self.url,self.station,self.health,
                                                     generation=self._relay_generation)
        else:
            self.reconnects+=1
        if parser is not None:
            def report(title):
                if not self._stop.is_set():self.metadata.title(self._metadata_token,title)
            parser.on_title=report
            for title in parser.initial_titles:report(title)
            parser.initial_titles.clear()

    def _run_transcode(self):
        ffmpeg=shutil.which('ffmpeg')
        if not ffmpeg:
            if self.hls:raise catalog.SourceError('ffmpeg is required for HLS')
            return False
        if self.hls:
            source=catalog.hls_audio(self.url,self._stop)
            input_args=['-format_whitelist','mpegts,aac,mp3,mov']
            kbps=self.transcode_kbps or 64
        else:
            response,parser,prefix,_=catalog.verified_stream(self.url,10,self.allow_private,icy_metadata=True)
            source=self._transcode_audio(response,parser,prefix)
            input_args=['-f','aac' if parser.codec=='AAC' else 'mp3']
            kbps=self.transcode_kbps
        cmd=[
            ffmpeg,'-nostdin','-hide_banner','-loglevel','error',
            '-protocol_whitelist','pipe',*input_args,'-i','pipe:0',
            '-vn','-ac','1','-ar','44100',
            '-c:a','libmp3lame','-b:a',f'{kbps}k','-f','mp3','pipe:1',
        ]
        self.content_type='audio/mpeg'
        self.bitrate=kbps
        try:
            proc=subprocess.Popen(cmd,stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.DEVNULL)
        except OSError:
            if not self.hls:response.close()
            raise
        self._proc=proc

        def feed_upstream():
            try:
                with proc.stdin:
                    for chunk in source:
                        if self._stop.is_set():break
                        proc.stdin.write(chunk)
                        proc.stdin.flush()
            except BrokenPipeError:pass
            except Exception as exc:self.error=str(exc)
            finally:source.close()

        feeder=threading.Thread(target=feed_upstream,daemon=True)
        feeder.start()
        try:
            first=proc.stdout.read(4096)
            if not first:
                raise catalog.SourceError(self.error or 'ffmpeg relay produced no audio')
            if self.hls:self._register_metadata()
            self._push(first)
            self._ready.set()
            while not self._stop.is_set():
                chunk=proc.stdout.read(4096)
                if not chunk:break
                self._push(chunk)
        finally:
            proc.stdout.close()
            if proc.poll() is None:proc.terminate()
            try:proc.wait(timeout=2)
            except subprocess.TimeoutExpired:
                proc.kill();proc.wait()
            feeder.join(timeout=2)
            self._proc=None
        return True

    def _transcode_audio(self,response,parser,prefix):
        codec=parser.codec
        aligner=_FrameAligner(codec)
        failures=0
        try:
            while not self._stop.is_set() and failures<6:
                try:
                    if response is None:
                        response,parser,prefix,_=catalog.verified_stream(self.url,10,self.allow_private,icy_metadata=True)
                        if parser.codec!=codec:
                            raise catalog.SourceError('upstream codec changed during transcode reconnect')
                        aligner.reset()
                    self._register_metadata(parser)
                    try:response.fp.raw._sock.settimeout(12)
                    except AttributeError:pass
                    aligned=aligner.feed(prefix)
                    if aligned:yield aligned
                    failures=0
                    while not self._stop.is_set():
                        raw=response.read1(4096)
                        if not raw:raise catalog.SourceError('upstream closed')
                        aligned=aligner.feed(parser.feed(raw))
                        if aligned:yield aligned
                except Exception:
                    failures+=1
                    self._stop.wait(min(0.5*failures,2.0))
                finally:
                    if response:response.close()
                    response=None
        finally:
            if response:response.close()

    def _run(self):
        try:
            if (self.hls or self.transcode_kbps) and self._run_transcode():
                return
            codec=None;aligner=None
            failures=0;reconnects=0
            while not self._stop.is_set() and failures<6:
                response=None
                t0=time.monotonic()
                try:
                    response,parser,prefix,br=catalog.verified_stream(self.url,10,self.allow_private,icy_metadata=True)
                    if codec and parser.codec!=codec:
                        raise catalog.SourceError('upstream codec changed during relay reconnect')
                    self._register_metadata(parser)
                    if not codec:
                        codec=parser.codec
                        aligner=_FrameAligner(codec)
                        self.content_type='audio/aac' if codec=='AAC' else 'audio/mpeg'
                        self.bitrate=br or 128
                        self._ready.set()
                    else:
                        aligner.reset()
                        reconnects+=1
                        print(f'[relay] upstream reconnected #{reconnects} in {time.monotonic()-t0:.2f}s ({codec} {self.bitrate}k)',flush=True)
                    try:response.fp.raw._sock.settimeout(12)
                    except AttributeError:pass
                    failures=0
                    aligned=aligner.feed(prefix)
                    if aligned:self._push(aligned)
                    last_rx=time.monotonic()
                    while not self._stop.is_set():
                        raw=response.read1(4096)
                        now=time.monotonic()
                        if now-last_rx>3.0:
                            print(f'[relay] upstream stall {now-last_rx:.1f}s (queued={self._queued//1024}KiB)',flush=True)
                        last_rx=now
                        if not raw:raise catalog.SourceError('upstream closed')
                        clean=parser.feed(raw)
                        if clean:
                            aligned=aligner.feed(clean)
                            if aligned:self._push(aligned)
                except Exception as exc:
                    failures+=1
                    if not self._ready.is_set():
                        self.error=str(exc)
                        break
                    if not self._stop.is_set():
                        print(f'[relay] upstream drop ({exc}); reconnecting (attempt {failures}/6, queued={self._queued//1024}KiB)',flush=True)
                    self._stop.wait(min(0.5*failures,2.0))
                finally:
                    if response:
                        try:response.close()
                        except Exception:pass
        except Exception as exc:
            self.error=str(exc)
        finally:
            self._ready.set()
            with self._cond:
                self._done=True
                self._cond.notify_all()

    def iter_chunks(self):
        while True:
            with self._cond:
                while not self._chunks and not self._done and not self._stop.is_set():
                    self._cond.wait(timeout=0.25)
                if self._chunks:
                    chunk=self._chunks.popleft()
                    self._queued-=len(chunk)
                    self._cond.notify_all()
                elif self._done or self._stop.is_set():
                    return
                else:
                    continue
            yield chunk

    def close(self):
        self._stop.set()
        proc=self._proc
        if proc:
            try:proc.terminate()
            except OSError:pass
        with self._cond:
            self._cond.notify_all()
        if self._thread.is_alive() and threading.current_thread() is not self._thread:
            self._thread.join(timeout=2.0)
        with self._cond:
            self._chunks.clear()
            self._queued=0

REMOTE_FILES = {f'/remote/{name}': (catalog.ROOT/'tools'/'remote'/name, mime)
                for name, mime in {
                    'remote.css': 'text/css', 'remote.mjs': 'text/javascript',
                    'globe.mjs': 'text/javascript', 'solar.mjs': 'text/javascript',
                    'recordings.mjs': 'text/javascript',
                }.items()}
REMOTE_FILES.update({
    '/remote': (catalog.ROOT/'tools/web/remote.html', 'text/html'),
    '/remote/remote.css': (catalog.ROOT/'tools/web/remote.css', 'text/css'),
    '/remote/remote.js': (catalog.ROOT/'tools/web/remote.js', 'text/javascript'),
    '/remote/textures/earth_day.jpg': (catalog.ROOT/'tools/web/textures/earth_day.jpg', 'image/jpeg'),
    '/remote/textures/earth_night.jpg': (catalog.ROOT/'tools/web/textures/earth_night.jpg', 'image/jpeg'),
    '/remote/textures/earth_clouds.jpg': (catalog.ROOT/'tools/web/textures/earth_clouds.jpg', 'image/jpeg'),
    '/remote/textures/earth_spec.jpg': (catalog.ROOT/'tools/web/textures/earth_spec.jpg', 'image/jpeg'),
    '/remote/legacy': (catalog.ROOT/'tools/remote/index.html', 'text/html'),
    '/remote/legacy.css': (catalog.ROOT/'tools/remote/remote.css', 'text/css'),
    '/remote/land.json': (catalog.ROOT/'assets/ne_110m_land.geojson', 'application/json'),
})

LIVE_CLOUDS_URL = 'https://clouds.matteason.co.uk/images/2048x1024/clouds.jpg'
LIVE_CLOUDS_MAX_AGE = 86400  # Daily satellite cloud refresh (24 hours)


class LiveCloudCache:
    """Daily-refreshed satellite cloud texture with zero-failure bundled fallback."""
    def __init__(self, cache_path, fallback_path):
        self.cache_path = pathlib.Path(cache_path) if cache_path is not None else None
        self.fallback_path = pathlib.Path(fallback_path)
        self.lock = threading.Lock()
        self.updated_at = None
        if self.cache_path and self.cache_path.exists():
            try:
                mtime = self.cache_path.stat().st_mtime
                self.updated_at = datetime.datetime.fromtimestamp(mtime, datetime.timezone.utc).isoformat()
            except OSError:
                pass

    def _is_stale(self):
        if self.cache_path is None: return False
        try:
            st = self.cache_path.stat()
            return st.st_size < 16384 or (time.time() - st.st_mtime) >= LIVE_CLOUDS_MAX_AGE
        except OSError:
            return True

    @staticmethod
    def _valid_jpeg(data):
        return (16384 <= len(data) <= 4 * 1024 * 1024
                and data.startswith(b'\xff\xd8\xff')
                and b'\xff\xd9' in data[-64:])

    def refresh(self):
        if self.cache_path is None: return False
        try:
            req = urllib.request.Request(LIVE_CLOUDS_URL, headers={'User-Agent': 'PixelRoamer/0.26'})
            with urllib.request.urlopen(req, timeout=20) as resp:
                data = resp.read(4 * 1024 * 1024 + 1)
            if not self._valid_jpeg(data):
                raise ValueError('unexpected or truncated cloud JPEG payload')
            self.cache_path.parent.mkdir(parents=True, exist_ok=True)
            tmp = None
            try:
                with tempfile.NamedTemporaryFile(dir=self.cache_path.parent, delete=False) as f:
                    tmp = pathlib.Path(f.name)
                    f.write(data)
                tmp.replace(self.cache_path)
                tmp = None
            finally:
                if tmp is not None:
                    try: tmp.unlink(missing_ok=True)
                    except OSError: pass
            with self.lock:
                self.updated_at = datetime.datetime.now(datetime.timezone.utc).isoformat()
            print(f'[clouds] updated daily live satellite cloud map ({len(data)//1024} KiB)', flush=True)
            return True
        except Exception as exc:
            print(f'[clouds] daily refresh skipped ({exc}); using cached/bundled map', file=sys.stderr, flush=True)
            return False

    def run_daily(self, stop):
        if self._is_stale():
            self.refresh()
        while not stop.wait(LIVE_CLOUDS_MAX_AGE):
            self.refresh()

    def read(self):
        if self.cache_path is not None:
            try:
                data = self.cache_path.read_bytes()
                if self._valid_jpeg(data):
                    return data, 'live'
            except OSError:
                pass
        return self.fallback_path.read_bytes(), 'bundled'

    def status(self):
        with self.lock:
            live = self.cache_path is not None and self.cache_path.exists()
            return {'cloudsSource': 'live' if live else 'bundled', 'cloudsUpdatedAt': self.updated_at}


def _land_data():
    def round_positions(value):
        if isinstance(value,list):return [round_positions(item) for item in value]
        return round(value,4)
    source=json.loads(REMOTE_FILES['/remote/land.json'][0].read_bytes())
    for feature in source['features']:
        geom=feature['geometry']
        geom['coordinates']=round_positions(geom['coordinates'])
    return source


def _light_data(store):
    path=catalog.ROOT/'include/night_lights.inc'
    try:
        tuples=re.findall(r'\{(-?\d+),(-?\d+),(-?\d+),(\d+)\}',path.read_text())
    except FileNotFoundError:
        tuples=[]
    if tuples:
        points=[list(map(int,point)) for point in tuples[:1600]]
    else:
        bins=collections.Counter()
        with store.lock:
            index=store._geo_index
        for station,lon,lat,*_ in index:
            cell=(round(lon/1.5)*1.5,round(lat/1.5)*1.5)
            bins[cell]+=1 if station.get('hasGeo') else .45
        points=[]
        for (lon,lat),density in bins.most_common(1600):
            l,b=math.radians(lon),math.radians(lat)
            coordinates=(math.cos(b)*math.sin(l),math.sin(b),math.cos(b)*math.cos(l))
            points.append([*(round(axis*32767) for axis in coordinates),
                           3 if density>=18 else 2 if density>=6 else 1])
    return {'scale':32767,'points':points}


def _banks_data(store):
    assets=catalog.ROOT/'assets'
    curated=json.loads((assets/'preset-banks.json').read_bytes())
    featured={'name':'Featured','stations':[
        {'id':station['id'],'label':station['displayName']} for station in CURATED_STATIONS
    ]}
    banks=[featured,*curated]
    ids={entry['id'] for bank in banks for entry in bank['stations']}
    with store.lock:
        stations={s['id']:s for s in store.data['stations'] if s['id'] in ids}
    stations.update((s['id'],s) for s in CURATED_STATIONS)
    if ids-stations.keys() and (assets/'global-catalog.json').exists():
        bundled=json.loads((assets/'global-catalog.json').read_bytes())
        for station in bundled['stations']:
            if station['id'] in ids:stations.setdefault(station['id'],station)
    for bank in banks:
        for entry in bank['stations']:
            station=stations.get(entry['id'])
            if not station:continue
            entry.update(name=station['name'],country=station.get('country',''),
                         cc=station.get('countryCode',''),genre=station.get('genre',''),
                         bitrate=station.get('bitrate',128),urls=station.get('urls',[])[:3],
                         timezone=station_timezone(station))
            if station.get('hasGeo'):
                entry.update(lon=station['longitude'],lat=station['latitude'])
    return banks


def create_server(address,store,allow_private=False,relay_buffer_kb=512,transcode_kbps=0,
                  refresh_hours=0,catalog_path=None,data_dir=None,live_clouds=False):
    catalog_path=pathlib.Path(catalog_path) if catalog_path is not None else None
    events=EventStream()
    state=NowPlayingState(events.publish,catalog_path.with_name('presets.json') if catalog_path else None)
    browser_state=NowPlayingState(events.publish)
    preview_state=NowPlayingState(events.publish)
    media_path=re.compile(r'/api/recordings/([0-9a-f]{32})/(audio|download|clip)')
    audit_dir=pathlib.Path(data_dir)/'audit' if data_dir is not None else None
    cloud_cache=LiveCloudCache(pathlib.Path(data_dir)/'live_clouds.jpg' if data_dir is not None else None,
                               catalog.ROOT/'tools/web/textures/earth_clouds.jpg')
    refresh_lock=threading.Lock()
    relay_lock=threading.Lock()
    active_relays=set()
    closed_reconnects=0
    geo_lock=threading.Lock()
    geo_cache={}
    geo_sources={
        '/api/geo/land':_land_data,
        '/api/geo/lights':lambda:_light_data(store),
        '/api/banks':lambda:_banks_data(store),
    }

    def relay_health():
        data=store.data
        count=len(data['stations'])
        updated=data.get('fetchedAt',data.get('updatedAt'))
        with relay_lock:
            health=[relay.health() for relay in active_relays]
            reconnects=closed_reconnects+sum(item['reconnects'] for item in health)
        return dict(catalogCount=count,catalogUpdatedAt=updated,activeRelays=len(health),
                    bufferedBytes=sum(item['buffered'] for item in health),
                    bufferCapacity=sum(item['capacity'] for item in health),reconnects=reconnects,
                    transcodeKbps=transcode_kbps,refreshHours=refresh_hours)

    def history():
        items=[item for source in (state,browser_state,preview_state) for item in source.tracks()['items']]
        return {'items':sorted(items,key=lambda item:item['ts'],reverse=True)[:100]}

    def playing(*,sse=False):
        now=state.now()
        preview=preview_state.now()
        browser=browser_state.now()
        reported_playing=now['device'].get('playing')
        adv_relay=now['relay'] and now['relay']['state']=='streaming'
        adv_active=(reported_playing and time.time()-now['deviceSeenAt']<DEVICE_STATUS_TTL
                    or reported_playing is not False and adv_relay)
        if not sse and browser['relay'] and browser['relay']['state']=='streaming':
            foreground=browser
        elif not adv_active and preview['relay'] and preview['relay']['state']=='streaming':
            foreground=preview
        else:
            foreground=now
        result=dict(now)
        result.update((key,foreground[key]) for key in ('station','url','title','updatedAt','relay'))
        if sse:
            result['preview']={key:preview[key] for key in ('station','url','title','updatedAt','relay')}
            result['location']=store.station_position(now['device'].get('url') or now['url'])
        return result

    def event_data(name):
        if name=='history':return history()
        if name=='presets':return state.presets()
        now=playing(sse=True)
        device=dict(now.pop('device'),lastSeenAt=now.pop('deviceSeenAt'))
        return dict(nowplaying=now,device=device,presets=state.presets()['slots'],
                    historyCount=len(history()['items']),relay=relay_health())

    def refresh_catalog():
        try:
            fresh=store.refresh(catalog_path)
            with geo_lock:
                geo_cache.pop('/api/geo/lights',None)
                geo_cache.pop('/api/banks',None)
            events.publish('state')
            return fresh
        except Exception as exc:
            print(f'[catalog] refresh failed: {exc}',file=sys.stderr,flush=True)
            raise

    def refresh_worker():
        try:refresh_catalog()
        except Exception:pass
        finally:refresh_lock.release()

    def refresh_periodically(stop):
        while not stop.wait(refresh_hours*3600):
            if refresh_lock.acquire(blocking=False):refresh_worker()

    class Server(http.server.ThreadingHTTPServer):
        def server_close(self):
            self.refresh_stop.set()
            with events.changed:
                events.closed=True
                events.changed.notify_all()
            if self.recorder:self.recorder.close()
            super().server_close()

    class Handler(http.server.SimpleHTTPRequestHandler):
        def __init__(self,*args,**kwargs):super().__init__(*args,directory=str(catalog.ROOT/'simulator'),**kwargs)
        def json(self,data,status=200):
            self.send_body(_json_bytes(data),'application/json; charset=utf-8',status)
        def send_body(self,body,content_type,status=200,*,cache='no-store'):
            self.send_response(status);self.send_header('Content-Type',content_type)
            self.send_header('Cache-Control',cache);self.send_header('Content-Length',str(len(body)))
            self.end_headers()
            if self.command!='HEAD':self.wfile.write(body)
        def send_remote(self,path):
            file,mime=REMOTE_FILES[path]
            body=file.read_bytes()
            if path=='/remote/legacy':
                body=body.replace(b'/remote/remote.css',b'/remote/legacy.css')
            if mime.startswith('image/'):
                self.send_body(body,mime,cache='public, max-age=86400')
            else:
                self.send_body(body,mime+'; charset=utf-8')
        def send_events(self):
            subscriber=EventSubscriber()
            with events.changed:events.subscribers.add(subscriber)
            self.protocol_version='HTTP/1.1'
            self.close_connection=True
            self.connection.settimeout(5)
            def write(payload):
                block=f'{len(payload):X}\r\n'.encode()+payload+b'\r\n'
                self.wfile.write(block)
                self.wfile.flush()
            def send(name):
                write(f'event: {name}\ndata: '.encode()+_json_bytes(event_data(name))+b'\n\n')
            try:
                self.send_response(200)
                self.send_header('Content-Type','text/event-stream')
                self.send_header('Cache-Control','no-cache')
                self.send_header('Connection','keep-alive')
                self.send_header('Transfer-Encoding','chunked')
                self.send_header('X-Accel-Buffering','no')
                self.end_headers()
                send('state')
                last_ping=time.monotonic()
                while True:
                    with events.changed:
                        events.changed.wait_for(lambda:events.closed or subscriber.pending,timeout=1)
                        if events.closed:break
                        pending=tuple(subscriber.pending)
                        subscriber.pending.clear()
                    # This connection is dedicated to SSE. A readable socket means EOF or
                    # another request, so release the subscriber even between heartbeats.
                    if select.select([self.connection],[],[],0)[0]:break
                    for name in pending:send(name)
                    now=time.monotonic()
                    if now-last_ping>=15:
                        write(b': ping\n\n')
                        last_ping=now
                self.wfile.write(b'0\r\n\r\n')
            except OSError:
                pass
            finally:
                self.close_connection=True
                with events.changed:events.subscribers.discard(subscriber)
        def read_json(self,limit=4096):
            if self.headers.get('Transfer-Encoding'):
                raise ValueError('Transfer-Encoding is unsupported')
            if self.headers.get_content_type()!='application/json':
                raise ValueError('Expected application/json')
            size=int(self.headers.get('Content-Length','0'))
            if not 0<size<=limit:raise ValueError('Invalid JSON body size')
            self.connection.settimeout(5)
            body=self.rfile.read(size)
            if len(body)!=size:raise ValueError('Incomplete JSON body')
            data=json.loads(body.decode('utf-8'))
            if not isinstance(data,dict):raise ValueError('Expected a JSON object')
            return data
        def send_recording(self, match, query, head=False):
            if self.server.recorder is None:
                self.json({'error':'Recording storage is disabled'},404);return
            uid, operation = match.groups()
            try:
                run, path = self.server.recorder.get(uid)
                audio = path.open('rb')
            except (KeyError,FileNotFoundError):
                self.json({'error':'Recording file is unavailable'},404);return
            with audio:
                size = os.fstat(audio.fileno()).st_size
                start,end = 0,size
                status = 200
                if operation=='clip':
                    try:
                        params = urllib.parse.parse_qs(query)
                        clip_start,clip_end = (float(params[key][0]) for key in ('start','end'))
                        if not 0<=clip_start<clip_end<=run['duration']+.001:
                            raise ValueError()
                        start,end = clip_span(audio,run['codec'],clip_start,min(clip_end,run['duration']))
                    except (KeyError,ValueError):
                        self.json({'error':'Choose a clip interval within the recording'},400);return
                elif self.headers.get('Range'):
                    requested = re.fullmatch(r'bytes=([0-9]{0,20})-([0-9]{0,20})',self.headers['Range'])
                    if requested:
                        low,high = requested.groups()
                        if low:
                            start = int(low)
                            end = min(size,int(high)+1) if high else size
                        elif high:
                            start = max(0,size-int(high))
                    if not requested or not (low or high) or start>=end:
                        self.send_response(416);self.send_header('Content-Range',f'bytes */{size}')
                        self.send_header('Content-Length','0');self.end_headers();return
                    status = 206
                self.send_response(status)
                self.send_header('Content-Type',AUDIO_TYPES[run['codec']])
                self.send_header('Content-Length',str(end-start))
                self.send_header('Cache-Control','no-store')
                if operation!='clip':
                    self.send_header('Accept-Ranges','bytes')
                if status==206:
                    self.send_header('Content-Range',f'bytes {start}-{end-1}/{size}')
                if operation!='audio':
                    filename = path.name if operation=='download' else path.stem+'-clip'+path.suffix
                    self.send_header('Content-Disposition',f'attachment; filename="{filename}"')
                self.end_headers()
                if head:return
                audio.seek(start)
                remaining = end-start
                try:
                    while remaining and (block := audio.read(min(65536,remaining))):
                        self.wfile.write(block)
                        remaining -= len(block)
                except (BrokenPipeError,ConnectionResetError):
                    pass
        def require_api_token(self):
            expected=os.environ.get('ROAMER_API_TOKEN','').strip()
            if not expected:return True
            token=(self.headers.get('X-Roamer-Token') or '').strip()
            if not token:
                auth=(self.headers.get('Authorization') or '').strip()
                if auth.lower().startswith('bearer '):token=auth[7:].strip()
            if token and hmac.compare_digest(token,expected):return True
            self.json({'error':'API token required'},401)
            return False
        def do_HEAD(self):
            path = urllib.parse.urlsplit(self.path)
            match = media_path.fullmatch(path.path)
            if match:
                if not self.require_api_token():return
                self.send_recording(match,path.query,head=True)
            elif path.path=='/remote/textures/clouds-live.jpg':
                body,src=cloud_cache.read()
                info=cloud_cache.status()
                self.send_response(200);self.send_header('Content-Type','image/jpeg')
                self.send_header('Cache-Control','public, max-age=3600')
                self.send_header('X-Clouds-Source',src)
                if info['cloudsUpdatedAt']:self.send_header('X-Clouds-Updated',info['cloudsUpdatedAt'])
                self.send_header('Content-Length',str(len(body)))
                self.end_headers()
            elif path.path in REMOTE_FILES:
                self.send_remote(path.path)
            else:
                super().do_HEAD()
        def do_POST(self):
            path=urllib.parse.urlsplit(self.path).path
            if path not in ('/api/remote/cmd','/api/device/state','/api/history/clear',
                            '/api/recordings/schedule','/api/recordings/cancel',
                            '/api/device/presets','/api/catalog/refresh'):
                self.json({'error':'Unknown endpoint'},404);return
            origin=self.headers.get('Origin')
            if origin and (origin not in ('http://'+self.headers.get('Host',''),
                                         'https://'+self.headers.get('Host',''))):
                self.json({'error':'Cross-origin request rejected'},403);return
            if path!='/api/device/state' and not self.require_api_token():
                return
            try:
                if path=='/api/history/clear':
                    for source in (state,browser_state,preview_state):source.clear()
                    self.json({'ok':True})
                elif path=='/api/catalog/refresh':
                    started=refresh_lock.acquire(blocking=False)
                    if started:threading.Thread(target=refresh_worker,daemon=True).start()
                    self.json({'ok':True,'started':started},202)
                else:
                    try:data=self.read_json(12288 if path=='/api/device/presets' else 4096)
                    except (OSError,ValueError,RecursionError):raise ValueError('Invalid JSON body')
                    if path.startswith('/api/recordings/'):
                        recorder = self.server.recorder
                        if recorder is None:
                            self.json({'error':'Recording storage is disabled'},503)
                        elif path.endswith('/schedule'):
                            self.json({'job':recorder.add(data)},201)
                        else:
                            recorder.cancel(data.get('id'))
                            self.json({'ok':True})
                    elif path=='/api/remote/cmd':
                        self.json({'ok':True,'seq':state.submit(data)})
                    elif path=='/api/device/presets':
                        self.json(state.update_presets(data))
                    else:
                        state.report(data)
                        self.json({'ok':True})
            except ValueError as exc:self.json({'error':str(exc)},400)
            except KeyError as exc:self.json({'error':exc.args[0]},404)
            except OSError:self.json({'error':'Could not update recording storage'},503)
        def do_GET(self):
            path=urllib.parse.urlsplit(self.path)
            if path.path in ('/audit','/audit/health.json'):
                page = path.path=='/audit'
                content_type = 'text/html' if page else 'application/json'
                if audit_dir:
                    try:
                        report = (audit_dir/('health.html' if page else 'health.json')).read_bytes()
                    except FileNotFoundError:
                        pass
                    else:
                        self.send_body(report,content_type+'; charset=utf-8');return
                if page:
                    self.send_body(b'<!doctype html><html lang="en"><meta charset="utf-8">'
                                   b'<title>Catalog health</title><a href="/remote">Pixel Roamer Remote</a>'
                                   b'<h1>Catalog health</h1><p>Generate a report with '
                                   b'<code>python3 tools/audit_catalog.py</code> and write it to '
                                   b'<code>audit/</code> inside the relay data directory.</p></html>',
                                   'text/html; charset=utf-8')
                else:
                    self.json({'error':'No catalog audit report available'},404)
                return
            if path.path=='/api/recordings':
                if not self.require_api_token():return
                recorder = self.server.recorder
                self.json(recorder.snapshot() if recorder else {'enabled':False,'jobs':[],'recordings':[]});return
            match = media_path.fullmatch(path.path)
            if match:
                if not self.require_api_token():return
                self.send_recording(match,path.query);return
            if path.path=='/remote/textures/clouds-live.jpg':
                body,src=cloud_cache.read()
                info=cloud_cache.status()
                self.send_response(200);self.send_header('Content-Type','image/jpeg')
                self.send_header('Cache-Control','public, max-age=3600')
                self.send_header('X-Clouds-Source',src)
                if info['cloudsUpdatedAt']:self.send_header('X-Clouds-Updated',info['cloudsUpdatedAt'])
                self.send_header('Content-Length',str(len(body)))
                self.end_headers()
                if self.command!='HEAD':self.wfile.write(body)
                return
            if path.path in REMOTE_FILES:
                self.send_remote(path.path);return
            if path.path in geo_sources:
                with geo_lock:
                    if path.path not in geo_cache:geo_cache[path.path]=_json_bytes(geo_sources[path.path]())
                    body=geo_cache[path.path]
                self.send_body(body,'application/json; charset=utf-8',cache='max-age=86400');return
            if path.path=='/api/events':
                self.send_events();return
            if path.path=='/api/device/presets':
                self.json(state.presets());return
            if path.path=='/api/relay/health':
                self.json(relay_health());return
            if path.path=='/api/remote/globe':
                self.json(store._web_index()[1]);return
            if path.path=='/api/remote/viewport':
                q=urllib.parse.parse_qs(path.query)
                try:
                    lon=float(q.get('lon',['0'])[0]);lat=float(q.get('lat',['0'])[0])
                    rad=float(q.get('radius',['12'])[0]);lim=int(q.get('limit',['320'])[0])
                    if not (-180<=lon<=180 and -90<=lat<=90 and 0.1<=rad<=90):raise ValueError
                    self.json(store.web_viewport(lon,lat,rad,lim))
                except ValueError:self.json({'error':'Invalid viewport coordinates'},400)
                return
            if path.path=='/api/remote/search':
                q = urllib.parse.parse_qs(path.query)
                try:
                    offset = max(0,min(60000,int(q.get('offset',['0'])[0])))
                    self.json(store.web_search(*(q.get(key,[''])[0][:120] for key in ('q','city','genre')),offset))
                except ValueError:self.json({'error':'Invalid search page'},400)
                return
            if path.path=='/api/remote/stations':
                q = urllib.parse.parse_qs(path.query)
                entries, _ = store._web_index()
                ids = q.get('id', [])[:24]
                self.json({'stations': [entries[uid][0] for uid in ids if uid in entries]});return
            if path.path=='/api/nowplaying':
                self.json(playing());return
            if path.path=='/api/history':
                self.json(history());return
            if path.path=='/api/device/poll':
                try:
                    qs=urllib.parse.parse_qs(path.query,keep_blank_values=True)
                    since=qs.get('since',['0'])
                    if len(since)!=1 or not re.fullmatch('[0-9]{1,20}',since[0]):raise ValueError()
                    init_flag=qs.get('init')==['1']
                    self.json(state.poll(int(since[0]),init=init_flag))
                except ValueError:self.json({'error':'Invalid command sequence'},400)
                return
            if path.path=='/api/device/search':
                try:
                    q=urllib.parse.parse_qs(path.query)
                    query=(q.get('q') or [''])[0][:80]
                    offset=max(0,min(60000,int((q.get('offset') or ['0'])[0])))
                    limit=max(1,min(24,int((q.get('limit') or ['12'])[0])))
                    self.json(store.device_search(query,offset,limit,full_names=q.get('full')==['1']))
                except ValueError:self.json({'error':'Invalid query'},400)
                return
            if path.path=='/api/device/region':
                try:
                    q=urllib.parse.parse_qs(path.query)
                    lon=float((q.get('lon') or ['0'])[0]);lat=float((q.get('lat') or ['0'])[0])
                    offset=max(0,min(60000,int((q.get('offset') or ['0'])[0])))
                    limit=max(1,min(24,int((q.get('limit') or ['24'])[0])))
                    zoom=int(q['zoom'][0]) if 'zoom' in q else None
                    if zoom is not None and not 0<=zoom<=7:raise ValueError()
                    if not math.isfinite(lon+lat) or not -180<=lon<=180 or not -90<=lat<=90:raise ValueError()
                    self.json(store.device_region(lon,lat,offset,limit,zoom))
                except ValueError:self.json({'error':'Invalid coordinates'},400)
                return
            if path.path=='/api/device/random':
                self.json(store.device_random())
                return
            if path.path=='/favicon.ico':
                self.send_body(b'','image/x-icon',204);return
            if path.path=='/relay':
                q=urllib.parse.parse_qs(path.query)
                target=(q.get('url') or [''])[0]
                if not catalog.valid_url(target):
                    self.json({'error':'Invalid stream URL'},400);return
                hls=q.get('hls')==['1'] or urllib.parse.urlsplit(target).path.lower().endswith('.m3u8')
                if hls:
                    try:catalog.public_address(target,allow_fake_ip=False)
                    except (catalog.SourceError,OSError) as exc:
                        self.json({'error':str(exc)[:180]},502);return
                preview=q.get('preview')==['1']
                metadata=preview_state if preview else browser_state if q.get('browser')==['1'] else state
                relay=BufferedRelay(target,allow_private=allow_private,
                                    buffer_bytes=relay_buffer_kb*1024,
                                    transcode_kbps=transcode_kbps,metadata=metadata,
                                    station=store.station_name(target) or urllib.parse.urlsplit(target).hostname,
                                    hls=hls)
                with relay_lock:active_relays.add(relay)
                try:
                    try:
                        content_type,bitrate=relay.start()
                    except Exception as exc:
                        store.mark_bad_url(target)
                        self.json({'error':str(exc)[:180]},502);return
                    self.send_response(200)
                    self.send_header('Content-Type',content_type)
                    self.send_header('icy-br',str(bitrate))
                    self.send_header('X-Roamer-Relay','1')
                    self.send_header('Cache-Control','no-store')
                    self.send_header('Connection','close')
                    if preview:self.send_header('Access-Control-Allow-Origin','*')
                    self.end_headers()
                    self.close_connection=True
                    for chunk in relay.iter_chunks():
                        self.wfile.write(chunk);self.wfile.flush()
                except OSError:pass
                finally:
                    nonlocal closed_reconnects
                    relay.close()
                    with relay_lock:
                        closed_reconnects+=relay.health()['reconnects']
                        active_relays.discard(relay)
                    events.publish('state')
                return
            if path.path=='/api/explore':
                try:
                    q=urllib.parse.parse_qs(path.query)
                    lon=float(q.get('lon',['0'])[0]);lat=float(q.get('lat',['0'])[0])
                    offset=max(0,min(60000,int(q.get('offset',['0'])[0])))
                    if not math.isfinite(lon+lat) or not -180<=lon<=180 or not -90<=lat<=90:raise ValueError()
                    zoom=int(q['zoom'][0]) if 'zoom' in q else None
                    if zoom is not None and not 0<=zoom<=7:raise ValueError()
                    self.json(store.explore(q.get('q',[''])[0][:160],offset,lon,lat,zoom,q.get('verify')==['1']))
                except ValueError:self.json({'error':'Invalid coordinates or page'},400)
                return
            if path.path=='/api/catalog':
                if urllib.parse.parse_qs(path.query).get('refresh')==['1']:
                    try:
                        data=refresh_catalog();self.json({'total':len(data['stations'])})
                    except Exception:self.json({'error':'目录刷新失败，保留已缓存的电台。'},503)
                else:
                    data=store.snapshot();data['total']=len(data['stations']);data['stations']=data['stations'][:24];self.json(data)
                return
            if path.path.startswith('/api/health/'):
                self.json(store.status(path.path.rsplit('/',1)[-1]));return
            if path.path.startswith('/stream/'):
                station=store.station(path.path.rsplit('/',1)[-1])
                if station is None:self.json({'error':'Unknown station'},404);return
                content_type='audio/mpeg'
                def set_format(codec):
                    nonlocal content_type
                    content_type='audio/aac' if codec=='AAC' else 'audio/mpeg'
                generator=stream(store,station,allow_private,set_format)
                try:first=next(generator)
                except Exception:self.json({'error':'当前电台的所有兼容线路均连接失败，请重试或换台。'},502);return
                self.send_response(200);self.send_header('Content-Type',content_type)
                self.send_header('Cache-Control','no-store');self.send_header('Connection','close');self.end_headers()
                self.close_connection=True
                try:
                    self.wfile.write(first);self.wfile.flush()
                    for chunk in generator:self.wfile.write(chunk);self.wfile.flush()
                except (BrokenPipeError,ConnectionResetError,catalog.SourceError):pass
                finally:generator.close()
                return
            super().do_GET()
    server=Server(address,Handler)
    server.refresh_stop=threading.Event()
    server.recorder=None
    try:
        if data_dir is not None:
            server.recorder=Recorder(data_dir,allow_private=allow_private)
    except Exception:
        server.server_close()
        raise
    if refresh_hours>0:
        threading.Thread(target=refresh_periodically,args=(server.refresh_stop,),daemon=True).start()
    if live_clouds and data_dir is not None:
        threading.Thread(target=cloud_cache.run_daily,args=(server.refresh_stop,),daemon=True).start()
    return server

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--bind',default='127.0.0.1',help='Bind address (use 0.0.0.0 for LAN Cardputer relay)')
    p.add_argument('--port',type=int,default=8765)
    p.add_argument('--relay-buffer-kb',type=int,default=512,help='In-memory server ring buffer per /relay client (KiB)')
    p.add_argument('--transcode-kbps',type=int,default=0,help='Optional ffmpeg MP3 transcode bitrate (e.g. 64; 0=passthrough)')
    p.add_argument('--proxy',default='',help='Optional upstream HTTP/HTTPS proxy URL (e.g. http://192.168.10.2:7890)')
    p.add_argument('--refresh-hours',type=float,default=0,help='Refresh the global catalog periodically (0=disabled)')
    p.add_argument('--data-dir',type=pathlib.Path,default=catalog.ROOT/'relay-data',
                   help='Persistent schedules and recordings (defaults to relay-data/)')
    p.add_argument('--catalog-path',type=pathlib.Path,default=catalog.ROOT/'assets/global-catalog.json',
                   help='Global snapshot path (defaults to assets/global-catalog.json)')
    a=p.parse_args()
    if not math.isfinite(a.refresh_hours) or not 0<=a.refresh_hours<=threading.TIMEOUT_MAX/3600:
        p.error('--refresh-hours must be a finite, non-negative interval')
    if a.proxy:
        os.environ['HTTP_PROXY']=a.proxy;os.environ['HTTPS_PROXY']=a.proxy
        os.environ['http_proxy']=a.proxy;os.environ['https_proxy']=a.proxy
    path=a.catalog_path
    bundled=catalog.ROOT/'assets/global-catalog.json'
    source=next(p for p in (path,bundled,catalog.ROOT/'assets/catalog.json') if p.exists())
    data=json.loads(source.read_text(encoding='utf-8'))
    server=create_server((a.bind,a.port),Store(data),relay_buffer_kb=a.relay_buffer_kb,
                         transcode_kbps=a.transcode_kbps,refresh_hours=a.refresh_hours,
                         catalog_path=path,data_dir=a.data_dir,live_clouds=True)
    print(f'Pixel Roamer: http://{a.bind}:{a.port}/index.html  (relay: /relay?url=... buffer={a.relay_buffer_kb}KiB catalog={len(data["stations"])} stations)',flush=True)
    try:server.serve_forever()
    except KeyboardInterrupt:pass
    finally:server.server_close()
