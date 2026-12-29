# WinINet Example

ตัวอย่างการใช้งาน **WinINet** บน Windows แบบไฟล์เดียว ไม่มี dependency ภายนอก
ใช้สำหรับดาวน์โหลดไฟล์, อ่านข้อความจาก HTTP/HTTPS, ตรวจ SHA-256 และตรวจไฟล์ PE เบื้องต้น

## Files

```text
wininet_example/
├── netlib.h       # header-only library
├── example.cpp    # CLI ตัวอย่างการเรียกใช้
└── README.md
```

- `netlib.h` เป็น header-only: ไม่ต้อง compile เป็น `.lib` หรือ `.dll` แยก
- `example.cpp` เป็นตัวอย่างการใช้งานจริงแบบ command line
- ไม่มีไฟล์ข้อมูล, config หรือ runtime file เพิ่มเติม

## Requirements

- Windows ที่มี WinINet (Windows Vista ขึ้นไป)
- C++ compiler ที่รองรับ C++11 ขึ้นไป
- Library ที่ต้อง link:
  - `wininet` — HTTP/HTTPS
  - `advapi32` — CryptoAPI สำหรับ SHA-256

## Build

### MinGW / MSYS2

```bash
g++ example.cpp -o example.exe -lwininet -ladvapi32 -static
```

### MSVC

```bat
cl /EHsc /std:c++17 example.cpp /link wininet.lib advapi32.lib
```

## Example Usage

```text
example.exe <url> <output-file> [sha256]
```

ตัวอย่าง:

```bash
example.exe https://example.com/file.zip file.zip
```

```bash
example.exe https://example.com/app.exe app.exe 0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef
```

Exit code:

| Code | Meaning |
|------|---------|
| `0` | สำเร็จ |
| `1` | argument ไม่ครบ |
| `2` | download ล้มเหลว |
| `3` | SHA-256 ไม่ตรง |

## API Summary

ทุกฟังก์ชันอยู่ใน namespace `netlib`

```cpp
struct Options {
    bool direct = false;
    bool insecure = false;
    unsigned timeoutSeconds = 300;
};

bool downloadFile(const std::string& url,
                  const std::string& destPath,
                  const Options& options = Options(),
                  std::string* error = nullptr);

bool fetchText(const std::string& url,
               std::string& out,
               const Options& options = Options(),
               std::string* error = nullptr,
               size_t maxBytes = 65536);

bool isValidSha256Hex(const std::string& value);

bool sha256FileMatches(const std::string& path,
                       const std::string& expected,
                       std::string* error = nullptr);

bool isPeFile(const std::string& path,
              std::string* error = nullptr);
```

`error` เป็น optional pointer; หากส่งเข้ามาและฟังก์ชันคืน `false` จะได้ข้อความอธิบายสาเหตุ

## Options

| Field | Default | Description |
|-------|---------|-------------|
| `direct` | `false` | `false` ใช้ proxy configuration ของระบบก่อน ถ้าเปิด session ไม่ได้จะ fallback เป็น direct; `true` ใช้ direct เลย |
| `insecure` | `false` | `true` จะข้าม TLS certificate validation (CN/date) |
| `timeoutSeconds` | `300` | timeout รวมของ request (ถ้าเป็น `0` จะใช้ 300) |

---

## Internal Structure

### 1. Session Management — `detail::openSession()`

ทุก operation จะเปิด WinINet session ใหม่ของตัวเอง:

```text
InternetOpenA(userAgent, accessType, ...)
```

ลำดับการเลือก access type:

1. `options.direct == true` → `INTERNET_OPEN_TYPE_DIRECT`
2. `options.direct == false` → `INTERNET_OPEN_TYPE_PRECONFIG`
3. ถ้า `PRECONFIG` เปิดไม่สำเร็จ → ลอง `INTERNET_OPEN_TYPE_DIRECT` อีกครั้ง

หลังจากเปิด session จะตั้งค่า timeout:

- `INTERNET_OPTION_CONNECT_TIMEOUT`: สูงสุด 15 วินาที, ต่ำสุด 1 วินาที
- `INTERNET_OPTION_SEND_TIMEOUT`: ตาม `timeoutSeconds`
- `INTERNET_OPTION_RECEIVE_TIMEOUT`: ตาม `timeoutSeconds`

ไม่ได้ใช้ global state ภายใน `netlib` แต่ละ call จึงแยก session ของตัวเอง

### 2. Request Flags — `detail::requestFlags()`

ทุก request ใช้ flag พื้นฐาน:

```text
INTERNET_FLAG_RELOAD
INTERNET_FLAG_NO_CACHE_WRITE
INTERNET_FLAG_PRAGMA_NOCACHE
INTERNET_FLAG_NO_UI
```

เพิ่มเติมตามเงื่อนไข:

- URL เป็น HTTPS (`url[4] == 's'`) → `INTERNET_FLAG_SECURE`
- `options.insecure == true` → `INTERNET_FLAG_IGNORE_CERT_CN_INVALID` และ `INTERNET_FLAG_IGNORE_CERT_DATE_INVALID`

### 3. HTTP Status Check — `detail::statusIsOk()`

อ่าน status code ด้วย:

```cpp
HttpQueryInfoA(handle,
    HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, ...)
```

- `200 OK` และ `206 Partial Content` ถือว่าผ่าน
- ถ้า query status ไม่ได้จะปล่อยให้ read loop เป็นตัวตัดสินผล

### 4. Content Length — `detail::readContentLength()`

อ่าน header `Content-Length` ถ้ามี:

- เก็บเป็น `unsigned long long`
- ถ้า server ไม่ส่ง header นี้ จะได้ `0`
- ใช้ตรวจตอนจบว่า received bytes ตรงกับ expected bytes หรือไม่

---

## `downloadFile()`

ลำดับการทำงาน:

1. ตรวจว่า `url` และ `destPath` ไม่ว่าง
2. เปิด WinINet session
3. เรียก `InternetOpenUrlA()` พร้อม header:

   ```text
   Accept: */*
   Accept-Encoding: identity
   ```

4. ตรวจ HTTP status
5. อ่าน `Content-Length` ถ้ามี
6. เปิดไฟล์ปลายทางด้วย:

   ```cpp
   CreateFileA(destPath, GENERIC_WRITE, 0, nullptr,
               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr)
   ```

   → ถ้าไฟล์มีอยู่แล้วจะถูก overwrite

7. วนอ่านข้อมูลทีละ 8192 bytes ด้วย `InternetReadFile()`
8. เขียนลงไฟล์ด้วย `WriteFile()` และตรวจจำนวน bytes ที่เขียนจริง
9. ตรวจ timeout ด้วย `GetTickCount64()` ในทุก iteration
10. `FlushFileBuffers()` และปิด handle ทั้งหมด
11. ตรวจผลลัพธ์:
    - ถ้ามี `Content-Length` และจำนวนที่ได้ไม่ตรง → ล้มเหลว
    - ถ้าได้ 0 bytes → ล้มเหลว
    - ถ้าล้มเหลว → `DeleteFileA(destPath)` ลบไฟล์ที่อาจไม่สมบูรณ์ทิ้ง

ข้อสังเกต:

- ไม่มี hard-coded ขนาดไฟล์สูงสุด
- ไม่มี resume / range request
- ถ้าเขียนไฟล์ไม่สำเร็จจะคืน error พร้อม path
- ถ้า timeout ระหว่างอ่าน จะคืน error พร้อมจำนวน bytes ที่อ่านได้

---

## `fetchText()`

ใช้สำหรับไฟล์ข้อความเล็ก ๆ เช่น version file, checksum file หรือ config text

ความต่างจาก `downloadFile()`:

- เก็บผลลัพธ์ใน `std::string` แทนการเขียนไฟล์
- อ่านทีละ 1024 bytes
- จำกัดขนาดด้วย `maxBytes` (default 65536)
- ถ้าข้อความเกิน `maxBytes` จะคืน `false`
- ตัด whitespace ต้น/ท้ายด้วย `trim()`
- ถ้าได้ข้อความว่างจะถือว่า fail

---

## SHA-256 — `detail::sha256File()` และ `sha256FileMatches()`

### `sha256File()`

ใช้ Windows CryptoAPI:

1. `CryptAcquireContextA()` ด้วย `PROV_RSA_AES`
2. ถ้าไม่ได้ → fallback เป็น `PROV_RSA_FULL`
3. `CryptCreateHash(CALG_SHA_256)`
4. อ่านไฟล์ทีละ 8192 bytes แล้วส่งเข้า `CryptHashData()`
5. ดึง digest 32 bytes ด้วย `CryptGetHashParam(HP_HASHVAL)`
6. แปลงเป็น lowercase hex 64 ตัวอักษร

### `sha256FileMatches()`

1. ตรวจว่า expected เป็น hex 64 ตัวอักษร
2. คำนวณ hash ของไฟล์จริง
3. เทียบค่าแบบ case-insensitive (`_stricmp`)
4. ถ้าไม่ตรง จะได้ error ที่บอกทั้ง expected และ actual

### `isValidSha256Hex()`

ตรวจรูปแบบเท่านั้น:

- ความยาวต้องเป็น 64
- ต้องเป็น `0-9`, `a-f`, `A-F`

---

## `isPeFile()`

ตรวจไฟล์ PE เบื้องต้น:

1. เปิดไฟล์แบบ binary
2. ต้องมีขนาดอย่างน้อย 64 bytes
3. สอง bytes แรกต้องเป็น `MZ`
4. อ่าน PE header offset จาก offset `0x3C` แบบ little-endian
5. ตรวจว่า offset ไม่เกินขนาดไฟล์
6. ตรวจ signature ที่ offset นั้นต้องเป็น `PE\0\0`

ฟังก์ชันนี้ตรวจเฉพาะโครงสร้าง PE เบื้องต้น:

- ไม่ได้ตรวจ machine type (x86/x64)
- ไม่ได้ตรวจ PE32 vs PE32+
- ไม่ได้ตรวจ sections หรือ digital signature

---

## `example.cpp` Flow

```text
main()
 ├─ ตรวจ argc
 ├─ ตั้งค่า netlib::Options
 ├─ netlib::downloadFile(url, output, options, &error)
 │   ├─ success → แสดง "Saved to ..."
 │   └─ fail    → แสดง error และ return 2
 ├─ ถ้ามี sha256 argument
 │   ├─ netlib::sha256FileMatches(output, expected, &error)
 │   ├─ success → แสดง "SHA-256 matches"
 │   └─ fail    → แสดง error และ return 3
 └─ netlib::isPeFile(output)
     ├─ true  → แสดง "File is a valid PE executable"
     └─ false → ไม่แสดงอะไร (ไม่ถือเป็น error ของ example)
```

## Error Handling

- ทุกฟังก์ชันหลักคืน `bool`
- รายละเอียด error ส่งผ่าน `std::string* error`
- ข้อความ error ประกอบด้วย:
  - error code จาก `GetLastError()` ในกรณี Win32 error
  - URL หรือ path ที่เกี่ยวข้อง
  - จำนวน bytes กรณี download ไม่ครบ/timeout
- ไม่มี exception ภายใน library

## Threading

- ไม่มี global mutable state
- แต่ละ call เปิด session และ file handle ของตัวเอง
- สามารถเรียกจากหลาย thread พร้อมกันได้ โดยแยก `std::string* error` และ output ของแต่ละ call

## Limitations

- ใช้ WinINet ซึ่งเป็น API ของ Windows เท่านั้น
- `direct=false` ใช้ proxy ของระบบ; ถ้าต้องการเลี่ยง proxy ให้ตั้ง `direct=true`
- `insecure=true` ปิด certificate checks บางส่วน ควรใช้เฉพาะกรณีที่จำเป็น
- ไม่มี retry / mirror / resume ภายใน `downloadFile()`
- `fetchText()` จำกัดขนาดข้อความ
- `isPeFile()` เป็นการตรวจระดับ header เท่านั้น
- `downloadFile()` เขียนทับไฟล์ปลายทางทันที และลบไฟล์เมื่อล้มเหลว
