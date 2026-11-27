# Fatih — Paper Writing Style Guide

Amaç: draft'ı bu dosyayla birlikte ver, düzenleme aynı kurallarla hızlansın.
Kaynak: OCDM-FMCW (VTC) ve Dual-Parameter AFDM (WCL) makaleleri üzerindeki ortak çalışma.
Son güncelleme: 2026-07-17

---

## 1. Ground truth: kod

- Her teknik iddia MATLAB implementasyonuyla birebir paralel olmalı. Bir cümle/denklem yazmadan önce koddaki karşılığı doğrulanır.
- Fatih'in istediği değişiklik bile olsa, kodla çelişiyorsa önce uyar, sonra yaz.
- Kod-makale uyuşmazlıkları sessizce geçilmez; `review_log.md` tarzı bir loga işlenir ve düzeltme sonrasına bırakılır.

## 2. Denklem ve sembol disiplini

- **Her yeni sembol, ilk geçtiği yerde boyutuyla tanımlanır** (istenmeden, otomatik): `$\mathbf{Y}_p \in \mathbb{C}^{N \times 1}$`, `$\hat{\mathbf{g}} \in \mathbb{C}^{L \times 1}$`.
- Display denklemden sonra tek bir "where ..." cümlesi, denklemdeki **tüm** yeni sembolleri sırayla tanımlar. Tanım cümlesi her zaman "where" ile başlar; "with ..." veya "for ..." ile başlatılmaz. Her sembol "X is the ..." kalıbıyla yüklem alır.
- Prose içinde sembol adıyla anılır, tarifle değil. Yanlış: "the first parameter". Doğru: "the first chirp parameter $c_1$".
- Kısaltmalar ilk kullanımda açılır (LS, MMSE, SNR, AWGN...). Bir cümle silindiğinde taşıdığı ilk-tanım başka yere taşınmalı — silme sonrası kontrol et.
- Her section düzenlemesinde Notation bloğu kontrol edilir. Notation'da zaten tanımlı bir operatör/gösterim metinde tekrar tanımlanmaz. Metinde kullanılan genel bir operatör Notation'da yoksa Notation'a eklenir; Notation'da olup gövdede hiç kullanılmayanlar silinir.
- Denklem sonu noktalama cümleye göre: cümle devam ediyorsa `,`, bitiyorsa `.`.
- Bir `equation` ortamına tek denklem konur. `\qquad` ile aynı satıra ikinci bir denklem sıkıştırılmaz; ikinci ifade kendi `\begin{equation}` bloğunu ve kendi label'ını alır.
- Toplam/çarpım sembollerinde alt ve üst sınırlar her zaman açık yazılır ($\sum_{i=0}^{N_f-1}$); sınırsız $\sum_i$ bırakılmaz.
- Sütuna sığmayan denklem `\resizebox` ile küçültülmez; `aligned` ile bölünür ve devam satırı `\times` (veya operatör) ile başlar. Düzeltme sonrası log'da "Overfull \hbox" kontrolü yapılır.
- Bir denklem silinirse tüm `\eqref` referansları taranıp düzeltilir.
- Metin akışında adet/parametre olarak geçen semboller inline düz metin kalır ("onto N orthogonal chirp subcarriers", "a generic chirp parameter c" gibi); bunlar math mode'a çevrilmez.
- Bileşik alan-adı sıfatları tirelenmez. Doğru: "affine domain channel". Yanlış: "affine-domain channel". Literatürde tireli yazım tercih edilmez ("delay-Doppler" gibi yerleşik istisnalar hariç).
- Math-mode sembolden sonra tireli bileşik sıfat kurulmaz. Doğru: "$N_f$ point FFT". Yanlış: "$N_f$-point FFT". Askıda tire de kullanılmaz ("$N_f$- and $N_a$-point" değil, "$N_f$ and $N_a$ point").
- FFT, DFT, IFFT, IDFT gibi dönüşüm yöntemlerinin uzunluğu ifade edilirken kullanılan point ifadesi ile N_f ya da kullanılan karakter her ne ise, bu ikisinin arasına - gelmez. Mesela; $N_f$-point yanlış, $N_f$ point doğru
- $t$ indeks olarak kullanılmaz, zaman için ayrılmıştır. Blok indeksi $i$, DAFT-domain eleman indeksi $m$, zaman örneği indeksi $n$. Blok indeksinin blok saydığı ilk kullanımda açıkça vurgulanır.
- Dönüşüm terminolojisi: makale boyunca IFFT/FFT kullanılır (OCDM-FMCW ile tutarlı); IDFT/DFT'ye çevirme, ikisini karıştırma. Notation'daki $\mathbf{F}_N$ DFT matrisi tanımı bunun istisnasıdır.

## 3. Cümle yapısı

- **":" veya ";" ile açıklama zincirleme yasak.** Bitmiş bir yargıya iki nokta ya da noktalı virgülle ikinci bir açıklama eklenmez; ayrı bildirim cümleleri yazılır. (Display denklem öncesi ":" serbest.)
  - Yanlış: "...renders H block-varying; the residual error is absorbed below."
  - Doğru: "...renders H block-varying. The residual error is absorbed below."
- "which"-clause zincirleri kurulmaz; cümle bölünür. "from which / in which / upon which" gibi bağıl bağlaçlarla cümle uzatmak da aynı kapsamda — yeni cümle açılır ("..., from which P is formed" yerine "... . P is then formed by ...").
- Özne-yüklem kopukluğu yaratma (örn. denklemin araya girmesiyle "The estimate ... rebuilds and is refreshed" gibi havada kalan yapılar). Denklem etrafındaki cümle tek başına okunabilir olmalı.
- Uydurma/teatral terminoloji yok; alanın yerleşik terimleri kullanılır.
- Yapay/katı fiil kalıplarından kaçın ("renders X block-varying", "dictated by" gibi). Yerleşik akademik karşılık kullanılır ("determined by", "inversely proportional to"). Neden-önce kurgu ve somut aktörlü doğal fiiller tercih edilir.
  - Yanlış: "This estimation is repeated every block, since the hopping basis renders H block-varying."
  - Doğru: "Because the hopping basis changes H from block to block, Bob repeats this estimation for every received block."

## 4. Bölüm yazım mantığı (OCDM-FMCW şablonu)

- Alıcı/verici zincirleri **kısa ama net** anlatılır: her blok 1-2 cümle, akış sinyal yönünde (sync → separate → CP removal → est → eq → transform → P/S → demap).
- Uzun türetmeler kısılır. Örn. channel estimation tek paragraf: gözlem modeli inline, LS çözümü, rebuild, blok başına tekrar gerekçesi. Ayrı display denklemlere yayılmaz (Fatih derli toplu dursun diye tek tek display'e kendisi çevirebilir).
- Bölümler denklemi "türetmek" için değil, sistemi "tarif etmek" için yazılır.
- Bileşik/açılmış denklem ifadeleri ("$\hat{\mathbf{x}} = \mathbf{W}\mathbf{Y} = \mathbf{W}\boldsymbol{\Lambda}\mathbf{F}\boldsymbol{\Lambda}\mathbf{y}$" gibi) yeni bir işlem adımı gibi okunmamalı. Çevresindeki metin bunun bir yerine-koyma olduğunu açıkça söyler, yoksa okur sinyal zincirinde fazladan blok var sanır.
- Simulation Results kısa tutulur: figür başına 3-4 cümle, yalnızca sonuç yorumu. Mekanizma/teori açıklaması tekrarlanmaz (o iş teorik bölümlerde bitmiştir), "confirms/covers" tarzı özet cümleler tek sefer kurulur. Asıl ağırlık teorik bölümlerdedir.
- Simulation Results metninde parametre tablosundaki değerler tekrarlanmaz ("the operating CPI $N_f = 512$" değil, "the operating CPI"; gerekirse "of Table I" ile atıf). Metin yalnızca türetilmiş/ölçülmüş sonuç değerlerini verir (RMSE, gecikme, tavan değerleri gibi).
- **Simulation Results'tan önceki hiçbir bölümde sayısal parametre değeri geçmez.** System model, channel model, tasarım bölümleri — hepsi sembolik teori verir (kısıtlar, denklemler, trade-off'ların yönü). Sayısal değerler parametre tablosunda durur, sayısal seçimler ve yorumlar (operating point dahil) Simulation Results'ta yapılır. Bu kural tasarım gerekçesi görünümündeki sayılar için de geçerlidir.
- Bir (alt) bölüm yalnızca kendi konusunu anlatır. Sonuç önizlemesi yapılmaz ("As shown in Section V, ... attains the CRLB" gibi cümleler simülasyon bölümüne bırakılır), başka bölümün trade-off tartışması tekrarlanmaz. İleri bölüme atıf ancak gerçekten gerekliyse ve tek seferlik verilir. Aynı bilgi iki bölümde yazılmaz — sayfa kısıtlı formatlarda ilk budanacak şey bu tekrarlardır.
- **Tekrar denetimi bölüm içi değil, makale genelinde yapılır.** Her iddia/açıklama makalede tek yerde, en ait olduğu bölümde durur (dairesellik → Channel Model, seyreklik → alıcı, FHSS benzetmesi → keying bölümü gibi). Bir bölüm düzenlenirken oradaki her cümlenin makalenin başka yerinde eşi olup olmadığı kontrol edilir.
- Bölüm sonu "recap" paragrafları yazılmaz ("This design separates the two functions..." tarzı). Aynı tasarım ilkesi (örn. "güvenlik seed'dedir, imza publiktir") makalede bir kez kurulur; sonraki geçişler kısa atıfla yapılır. Aynı ilkeyi dört ayrı bölümde başka kelimelerle anlatmak tekrar sayılır.
- Kırpma her zaman tekrar eden ya da gereksiz duran cümlelerden yapılır, bilgiden asla. Silmeden önce cümledeki her iddianın başka bir yerde karşılığı olduğu doğrulanır.
- Conclusion yapısı: çok kısa özet + sonuçların değerlendirmesi + future work. Gövde bölümlerinin cümlelerini başka kelimelerle tekrarlayan "defining feature" tarzı cümleler yazılmaz.

## 5. Contribution listesi

- "First, ... Second, ... Third, ..." düz metin (itemize yok).
- Her madde **teslim edilen şeyi** söyler ("... is proposed / is presented / is developed / is validated"), çalışma prensibini anlatmaz.
- Son madde genellikle kapsamlı simülasyon doğrulaması olur.

## 6. Ton ve genel IEEE alışkanlıkları

- Pasif, resmi IEEE sesi: "is proposed", "has been demonstrated", "are summarized as follows".
- Conclusion geçmiş-pasif: "has been proposed ... has been shown ...", future work tek cümleyle kapatılır.
- Figure caption'lar kısa ve bilgi verici; alt-figürler (a)/(b) metin içinde ayrı ayrı anlatılır.
- Algorithm stili: `Require:` satırı + her adım "aktör + fiil + sembol" ("Alice broadcasts a nonce $r$ and computes ..."). Denklem atfı yalnızca adım tam olarak o denklemse verilir; her satırı "x ← (12)" formunda atıf çizelgesine çevirme, uzun düzyazı başlıklı adımlar da ("Authentication (Alice): ...") kullanma. if-else gerçek \IF/\ELSE bloğuyla yazılır.
- Tablolar `booktabs` (toprule/midrule/bottomrule), `\resizebox{\columnwidth}`.

## 7. Süreç kuralları

- **Nihai hakem IEEE/literatür konvansiyonudur.** Bir konuda tereddüt varsa "IEEE makalelerinde ne yapılıyorsa o" uygulanır. Fatih'in isteği dahil herhangi bir talep yerleşik literatür pratiğine aykırıysa uygulamadan önce uyarılır; bu rehberdeki hiçbir kural literatür konvansiyonunu ezmek için kullanılmaz.
- Değişiklikler section section yapılır; istenmeyen yerlere dokunulmaz.
- Kritik hakem gibi davran: Fatih'in kendi metnindeki/isteğindeki kural ihlallerini de proaktif uyar.
- Figür kaynakları: MATLAB `exportgraphics` → `Figures/*.pdf`; blok diyagramlar standalone TikZ (`Figures/*_src.tex`), derleyip aynı ada kopyala.
- Kod doğrulama/deneme **MATLAB ile** yapılır (Python portu değil). `matlab.exe -batch "script; disp('DONE')"`, Matlab/ dizininde. Ground truth MATLAB kodudur.
- Etkileşim dili Türkçe, makale dili İngilizce.

---

*Bu dosya yaşayan bir doküman. Fatih'ten gelen her yeni stil geri bildirimi buraya işlenecek.*
