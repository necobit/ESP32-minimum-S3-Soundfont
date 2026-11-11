# Third-party notices

このリポジトリには、MIT（`LICENSE`）以外のライセンスのものが含まれます。

## SoundFont

| ファイル | ライセンス | 著作権者 |
|---|---|---|
| `data/TimGM6mb.sf2` | GPL-2（全文と著作権表記は `data/TimGM6mb_LICENSE.txt`） | Tim Brechbill (2004), David Bolton (2010) |

SoundFont はファームウェアとは別のファイルで、フラッシュの別のパーティション（`sf2data`、0x120000）に書き込み、
ファームウェアが起動時にデータとして読みます。ファームウェアのバイナリには含まれません。

GeneralUser GS はこのリポジトリに含めていません。使うときは上流（https://github.com/mrbumpy409/GeneralUser-GS ）から
入手してください。ライセンスは上流の `documentation/LICENSE.txt` です。

## CapsuleSampler

`lib/ESP32Soundfont/src/Reverb.{h,cpp}` は、wararyo/CapsuleSampler の EffectReverb を移植したものです。
エンベロープをブロック単位で更新する方式（`lib/ESP32Soundfont/src/Voice.{h,cpp}`）も CapsuleSampler にならっています。

- 入手元: https://github.com/wararyo/CapsuleSampler
- ライセンス: MIT

```
MIT License

Copyright (c) 2024 [these people](https://github.com/wararyo/CoreS3-Sampler-Playground/graphs/contributors)

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```
